// note_keyboard.hpp - plays notes from the computer keyboard or the mouse.
#pragma once

#include <QWidget>

#include <map>

// A piano that is also played with the computer keyboard, laid out as in
// Renoise and other trackers: the bottom two rows (Z S X D C...) start at the
// selected octave, the top two (Q 2 W 3 E...) one octave higher. Keys are
// recognised by position, so the layout is the same on every national keyboard.
class NoteKeyboard : public QWidget {
    Q_OBJECT
public:
    static constexpr int kMaxOctave = 7;

    explicit NoteKeyboard(QWidget *parent = nullptr);

    int octave() const
    {
        return octave_;
    }
    void setOctave(int octave); // octave 3 starts at middle C (60), as Yamaha counts
    void setPlaying(bool on);   // off: no notes, and keys keep their normal use
    void releaseAll();

    QSize sizeHint() const override;

signals:
    void noteOn(int note);
    void noteOff(int note);
    void octaveChanged(int octave);

protected:
    bool eventFilter(QObject *object, QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    int octave_ = 3;
    bool playing_ = true;
    std::map<int, int> held_; // scan code, or kMouse, -> note

    int baseNote() const;
    bool isHeld(int note) const;
    void press(int source, int note);
    void release(int source);
    bool handleKey(QKeyEvent &event);
    QRectF keyRect(int offset) const;
    int noteAt(const QPointF &pos) const; // -1: none
};
