#include "note_keyboard.hpp"

#include <QAbstractSpinBox>
#include <QApplication>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPainter>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace {

constexpr int kMouse = -1;
constexpr int kNotes = 32; // C up to the G two octaves higher
constexpr int kWhiteKeys = 19;

struct Key {
    int scanCode; // PC set 1, which Windows reports
    int offset;   // semitones above the selected octave
    char us;      // label where the real one is not known
};

constexpr Key kKeys[] = {
    // Z S X D C V G B H N J M , L . ; /
    {0x2C, 0, 'Z'},
    {0x1F, 1, 'S'},
    {0x2D, 2, 'X'},
    {0x20, 3, 'D'},
    {0x2E, 4, 'C'},
    {0x2F, 5, 'V'},
    {0x22, 6, 'G'},
    {0x30, 7, 'B'},
    {0x23, 8, 'H'},
    {0x31, 9, 'N'},
    {0x24, 10, 'J'},
    {0x32, 11, 'M'},
    {0x33, 12, ','},
    {0x26, 13, 'L'},
    {0x34, 14, '.'},
    {0x27, 15, ';'},
    {0x35, 16, '/'},
    // Q 2 W 3 E R 5 T 6 Y 7 U I 9 O 0 P [ = ]
    {0x10, 12, 'Q'},
    {0x03, 13, '2'},
    {0x11, 14, 'W'},
    {0x04, 15, '3'},
    {0x12, 16, 'E'},
    {0x13, 17, 'R'},
    {0x06, 18, '5'},
    {0x14, 19, 'T'},
    {0x07, 20, '6'},
    {0x15, 21, 'Y'},
    {0x08, 22, '7'},
    {0x16, 23, 'U'},
    {0x17, 24, 'I'},
    {0x0A, 25, '9'},
    {0x18, 26, 'O'},
    {0x0B, 27, '0'},
    {0x19, 28, 'P'},
    {0x1A, 29, '['},
    {0x0D, 30, '='},
    {0x1B, 31, ']'},
};

const Key *findKey(quint32 scanCode)
{
    for (const auto &k : kKeys)
        if (static_cast<quint32>(k.scanCode) == scanCode)
            return &k;
    return nullptr;
}

// What is printed on the key with the current keyboard layout.
QString keyLabel(const Key &key)
{
#ifdef Q_OS_WIN
    const UINT vk = MapVirtualKeyW(static_cast<UINT>(key.scanCode), MAPVK_VSC_TO_VK);
    if (const UINT c = MapVirtualKeyW(vk, MAPVK_VK_TO_CHAR) & 0xFFFF)
        return QString(QChar(static_cast<char16_t>(c)).toUpper());
#endif
    return QString(QLatin1Char(key.us));
}

bool isBlack(int offset)
{
    const int n = offset % 12;
    return n == 1 || n == 3 || n == 6 || n == 8 || n == 10;
}

// White keys to the left of this key.
int whiteKeysBefore(int offset)
{
    int count = 0;
    for (int i = 0; i < offset; ++i)
        count += !isBlack(i);
    return count;
}

// Number boxes still need the characters that numbers consist of.
bool isTyping(const QKeyEvent &event)
{
    auto *focus = QApplication::focusWidget();
    if (qobject_cast<QLineEdit *>(focus))
        return true;
    if (!qobject_cast<QAbstractSpinBox *>(focus) || event.text().isEmpty())
        return false;
    const auto c = event.text().front();
    return c.isDigit() || c == '-' || c == '+';
}

} // namespace

NoteKeyboard::NoteKeyboard(QWidget *parent) : QWidget(parent)
{
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setAccessibleName(tr("Note keyboard"));
    qApp->installEventFilter(this);
}

QSize NoteKeyboard::sizeHint() const
{
    return {kWhiteKeys * 36, 96};
}

int NoteKeyboard::baseNote() const
{
    return (octave_ + 2) * 12;
}

void NoteKeyboard::setOctave(int octave)
{
    octave = qBound(0, octave, kMaxOctave);
    if (octave == octave_)
        return;
    octave_ = octave; // held notes keep their pitch until released
    update();
    emit octaveChanged(octave_);
}

void NoteKeyboard::setPlaying(bool on)
{
    playing_ = on;
    if (!on)
        releaseAll();
}

bool NoteKeyboard::isHeld(int note) const
{
    return std::any_of(held_.begin(), held_.end(), [note](const auto &h) { return h.second == note; });
}

// The two rows overlap, so one note can be held by two keys: it starts with the
// first and stops with the last.
void NoteKeyboard::press(int source, int note)
{
    if (note < 0 || note > 127 || held_.contains(source))
        return;
    const bool sounding = isHeld(note);
    held_[source] = note;
    if (!sounding)
        emit noteOn(note);
    update();
}

void NoteKeyboard::release(int source)
{
    const auto it = held_.find(source);
    if (it == held_.end())
        return;
    const int note = it->second;
    held_.erase(it);
    if (!isHeld(note))
        emit noteOff(note);
    update();
}

void NoteKeyboard::releaseAll()
{
    while (!held_.empty())
        release(held_.begin()->first);
}

void NoteKeyboard::changeEvent(QEvent *event)
{
    if (event->type() == QEvent::EnabledChange)
    {
        if (!isEnabled())
            releaseAll();
        update();
    }
    QWidget::changeEvent(event);
}

bool NoteKeyboard::handleKey(QKeyEvent &event)
{
    const auto scanCode = event.nativeScanCode();
    const auto *key = findKey(scanCode);
    if (event.type() == QEvent::KeyRelease)
    {
        if (key && held_.contains(key->scanCode))
        {
            if (!event.isAutoRepeat())
                release(key->scanCode);
            return true;
        }
        return false;
    }
    if (event.modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))
        return false; // shortcuts
    if (isTyping(event))
        return false;
    // As in Renoise: / and * on the number pad change the octave.
    if (event.modifiers() & Qt::KeypadModifier)
    {
        if (event.key() != Qt::Key_Slash && event.key() != Qt::Key_Asterisk)
            return false;
        setOctave(octave_ + (event.key() == Qt::Key_Asterisk ? 1 : -1));
        return true;
    }
    if (!key)
        return false;
    if (!event.isAutoRepeat())
        press(key->scanCode, baseNote() + key->offset);
    return true;
}

bool NoteKeyboard::eventFilter(QObject *object, QEvent *event)
{
    // Without the key-up events, notes would hang when another window takes over.
    if (object == window() && event->type() == QEvent::WindowDeactivate)
        releaseAll();
    if (!playing_ || !isEnabled() || !window()->isActiveWindow() || QApplication::activePopupWidget() ||
        QApplication::activeModalWidget())
        return QWidget::eventFilter(object, event);

    switch (event->type())
    {
    case QEvent::KeyPress:
        if (handleKey(*static_cast<QKeyEvent *>(event)))
            return true;
        break;
    case QEvent::KeyRelease: {
        if (handleKey(*static_cast<QKeyEvent *>(event)))
            return true;
        // Enter finishes a number, after which the digit keys play again.
        const int k = static_cast<QKeyEvent *>(event)->key();
        if (auto *box = qobject_cast<QAbstractSpinBox *>(QApplication::focusWidget());
            box && (k == Qt::Key_Return || k == Qt::Key_Enter))
            box->clearFocus();
        break;
    }
    case QEvent::MouseButtonRelease:
        // So do the arrows of a number box (its text field is a child widget).
        if (auto *box = qobject_cast<QAbstractSpinBox *>(object))
            QMetaObject::invokeMethod(box, [box] { box->clearFocus(); }, Qt::QueuedConnection);
        break;
    default:
        break;
    }
    return QWidget::eventFilter(object, event);
}

QRectF NoteKeyboard::keyRect(int offset) const
{
    const double w = static_cast<double>(width()) / kWhiteKeys;
    const double x = whiteKeysBefore(offset) * w;
    if (isBlack(offset))
        return {x - w * 0.3, 0, w * 0.6, height() * 0.6};
    return {x, 0, w, static_cast<double>(height())};
}

int NoteKeyboard::noteAt(const QPointF &pos) const
{
    for (const bool black : {true, false})
        for (int i = 0; i < kNotes; ++i)
            if (isBlack(i) == black && keyRect(i).contains(pos))
                return baseNote() + i;
    return -1;
}

void NoteKeyboard::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && playing_)
        press(kMouse, noteAt(event->position()));
}

void NoteKeyboard::mouseMoveEvent(QMouseEvent *event)
{
    if (!(event->buttons() & Qt::LeftButton) || !playing_)
        return;
    const int note = noteAt(event->position());
    const auto it = held_.find(kMouse);
    if (it != held_.end() && it->second == note)
        return;
    release(kMouse);
    press(kMouse, note);
}

void NoteKeyboard::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton)
        release(kMouse);
}

void NoteKeyboard::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    if (!isEnabled())
        painter.setOpacity(0.4);
    for (const bool black : {false, true})
        for (int i = 0; i < kNotes; ++i)
        {
            if (isBlack(i) != black)
                continue;
            const int note = baseNote() + i;
            const auto rect = keyRect(i).adjusted(0.5, 0.5, -0.5, -0.5);
            const bool held = isHeld(note);
            painter.setPen(QColor(0x60, 0x60, 0x60));
            painter.setBrush(held         ? palette().color(QPalette::Highlight)
                             : note > 127 ? QColor(Qt::gray)
                             : black      ? QColor(0x28, 0x28, 0x28)
                                          : QColor(Qt::white));
            painter.drawRoundedRect(rect, 2, 2);

            QStringList labels;
            for (const auto &k : kKeys)
                if (k.offset == i)
                    labels.prepend(keyLabel(k));
            if (i % 12 == 0)
                labels.append(tr("C%1").arg(octave_ + i / 12));
            painter.setPen(held ? palette().color(QPalette::HighlightedText) : QColor(black ? Qt::white : Qt::black));
            painter.drawText(rect.adjusted(0, 0, 0, -4), Qt::AlignHCenter | Qt::AlignBottom, labels.join('\n'));
        }
}
