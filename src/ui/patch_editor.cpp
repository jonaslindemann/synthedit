#include "patch_editor.hpp"

#include "core/midi_session.hpp"

class PatchEditor::SetValue final : public QUndoCommand {
public:
    struct Change {
        int before, after;
    };
    using Changes = std::map<int, Change>; // by index

    // index: what the user changed
    SetValue(PatchEditor &editor, int index, Changes changes, int gesture)
        : editor_(editor), changes_(std::move(changes)), gesture_(gesture)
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
        if (gesture_ == 0 || next->gesture_ != gesture_)
            return false;
        bool changed = false;
        for (const auto &[index, change] : next->changes_)
            changes_.try_emplace(index, change).first->second.after = change.after;
        for (const auto &[index, change] : changes_)
            changed = changed || change.after != change.before;
        setObsolete(!changed);
        return true;
    }
    void undo() override
    {
        for (const auto &[index, change] : changes_)
            editor_.apply(index, change.before);
    }
    void redo() override
    {
        for (const auto &[index, change] : changes_)
            editor_.apply(index, change.after);
    }

private:
    PatchEditor &editor_;
    Changes changes_; // a drag can change several parameters
    int gesture_;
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
    const auto &all = patch_->device().parameters;
    const auto &p = all.at(static_cast<std::size_t>(index));
    const int before = patch_->get(p);
    if (raw == before)
        return;
    SetValue::Changes changes;
    if (edited)
    {
        const auto after = edited(*patch_, p, raw);
        for (std::size_t i = 0; i < all.size(); ++i)
            if (const int old = patch_->get(all[i]), now = after.get(all[i]); old != now)
                changes[static_cast<int>(i)] = {old, now};
    }
    else
        changes[index] = {before, raw};
    if (!changes.contains(index))
        emit valueRefused(index, before);
    if (!changes.empty())
        undo_.push(new SetValue(*this, index, std::move(changes), gesture));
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
