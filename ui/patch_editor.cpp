#include "patch_editor.hpp"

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

void PatchEditor::apply(int index, int raw)
{
    // Not Patch::set: undo must be able to restore an out-of-range value that
    // came from the synth.
    const auto &p = patch_->device().parameters.at(static_cast<std::size_t>(index));
    patch_->restore(p, raw);
    emit valueChanged(index, raw);
}
