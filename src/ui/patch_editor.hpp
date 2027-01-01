// patch_editor.hpp - the patch being edited, with undo.
#pragma once

#include <QObject>
#include <QUndoStack>

#include "core/synthcore.hpp"

class PatchEditor : public QObject {
    Q_OBJECT
public:
    explicit PatchEditor(QObject *parent = nullptr);

    // Replaces the patch and forgets the undo history.
    void load(const synth::Patch &patch);
    const std::optional<synth::Patch> &patch() const
    {
        return patch_;
    }
    QUndoStack &undoStack()
    {
        return undo_;
    }

    // Edits with the same non-zero gesture (one drag with the mouse) undo as one step.
    void setValue(int index, int raw, int gesture);

    void setName(const std::string &name);

    // Puts another voice in place of this one, as an edit that can be undone.
    void replace(const synth::Patch &patch, const QString &undoText);

signals:
    void loaded();
    void valueChanged(int index, int raw); // by an edit, undo or redo
    void nameChanged();                    // likewise
    void replaced();                       // likewise

private:
    class SetValue;
    class SetName;
    class Replace;
    std::optional<synth::Patch> patch_;
    QUndoStack undo_;

    void apply(int index, int raw);
};
