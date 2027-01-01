#include "patch_editor.hpp"

#include "core/midi_session.hpp"

class PatchEditor::SetValue final : public QUndoCommand {
public:
    SetValue(PatchEditor &editor, int index, int before, int after, int gesture)
        : editor_(editor), index_(index), before_(before), after_(after), gesture_(gesture)
    {
        const auto &p = editor.patch_->device().parameters.at(static_cast<std::size_t>(index));
        setText(QString::fromStdString(p.group + " " + p.name));
    }
    int id() const override
    {
        return 1;
    }
    bool mergeWith(const QUndoCommand *other) override
    {
        const auto *next = static_cast<const SetValue *>(other);
        if (gesture_ == 0 || next->gesture_ != gesture_ || next->index_ != index_)
            return false;
        after_ = next->after_;
        setObsolete(after_ == before_);
        return true;
    }
    void undo() override
    {
        editor_.apply(index_, before_);
    }
    void redo() override
    {
        editor_.apply(index_, after_);
    }

private:
    PatchEditor &editor_;
    int index_, before_, after_, gesture_;
};

class PatchEditor::SetName final : public QUndoCommand {
public:
    SetName(PatchEditor &editor, const std::string &name) : editor_(editor), before_(*editor.patch_), after_(before_)
    {
        after_.setName(name);
        setText(tr("Voice Name"));
    }
    // Whole patches, so that undo brings back the exact bytes.
    void undo() override
    {
        editor_.patch_ = before_;
        emit editor_.nameChanged();
    }
    void redo() override
    {
        editor_.patch_ = after_;
        emit editor_.nameChanged();
    }

private:
    PatchEditor &editor_;
    synth::Patch before_, after_;
};

class PatchEditor::Replace final : public QUndoCommand {
public:
    Replace(PatchEditor &editor, const synth::Patch &after, const QString &text)
        : QUndoCommand(text), editor_(editor), before_(*editor.patch_), after_(after)
    {}
    void undo() override
    {
        editor_.patch_ = before_;
        emit editor_.replaced();
    }
    void redo() override
    {
        editor_.patch_ = after_;
        emit editor_.replaced();
    }

private:
    PatchEditor &editor_;
    synth::Patch before_, after_;
};

PatchEditor::PatchEditor(QObject *parent) : QObject(parent)
{}

void PatchEditor::load(const synth::Patch &patch)
{
    undo_.clear();
    patch_ = patch;
    emit loaded();
}

void PatchEditor::setValue(int index, int raw, int gesture)
{
    if (!patch_)
        return;
    const int before = patch_->get(patch_->device().parameters.at(static_cast<std::size_t>(index)));
    if (raw != before)
        undo_.push(new SetValue(*this, index, before, raw, gesture));
}

void PatchEditor::setName(const std::string &name)
{
    if (!patch_)
        return;
    auto renamed = *patch_;
    renamed.setName(name);
    if (renamed.name() != patch_->name())
        undo_.push(new SetName(*this, name));
}

void PatchEditor::replace(const synth::Patch &patch, const QString &undoText)
{
    if (patch_ && !synth::differences(*patch_, patch).empty())
        undo_.push(new Replace(*this, patch, undoText));
}

void PatchEditor::apply(int index, int raw)
{
    // Not Patch::set: undo must be able to restore an out-of-range value that
    // came from the synth.
    const auto &p = patch_->device().parameters.at(static_cast<std::size_t>(index));
    patch_->restore(p, raw);
    emit valueChanged(index, raw);
}
