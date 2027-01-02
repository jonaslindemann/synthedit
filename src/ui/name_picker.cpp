#include "name_picker.hpp"

#include <QFrame>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListView>
#include <QPainter>
#include <QScreen>
#include <QSortFilterProxyModel>
#include <QStringListModel>
#include <QStyleOption>
#include <QVBoxLayout>

namespace {

// The list while it is open. Deletes itself when closed.
class Popup : public QFrame {
public:
    Popup(const QStringList &names, int current, NamePicker *picker)
        : QFrame(picker, Qt::Popup), edit_(new QLineEdit), view_(new QListView)
    {
        setAttribute(Qt::WA_DeleteOnClose);
        setObjectName("namePopup");
        setFrameShape(QFrame::StyledPanel);
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(6, 6, 6, 6);
        layout->setSpacing(6);
        edit_->setObjectName("nameSearch");
        edit_->setPlaceholderText(NamePicker::tr("Search"));
        edit_->setAccessibleName(NamePicker::tr("Search"));
        edit_->setClearButtonEnabled(true);
        edit_->installEventFilter(this);
        layout->addWidget(edit_);
        view_->setObjectName("nameList");
        view_->setEditTriggers(QAbstractItemView::NoEditTriggers);
        view_->setUniformItemSizes(true);
        view_->setFocusPolicy(Qt::NoFocus); // the keys go to the search field
        filter_.setSourceModel(&names_);
        filter_.setFilterCaseSensitivity(Qt::CaseInsensitive);
        names_.setStringList(names);
        view_->setModel(&filter_);
        layout->addWidget(view_);
        const auto show = [this](const QModelIndex &index) {
            view_->setCurrentIndex(index);
            view_->scrollTo(index, QAbstractItemView::PositionAtCenter);
        };
        connect(edit_, &QLineEdit::textChanged, this, [this, show](const QString &text) {
            filter_.setFilterFixedString(text.trimmed());
            show(filter_.index(0, 0));
        });
        const auto pick = [this, picker](const QModelIndex &index) {
            if (!index.isValid())
                return;
            const int row = filter_.mapToSource(index).row();
            close();
            emit picker->picked(row);
        };
        connect(view_, &QListView::clicked, this, pick);
        connect(edit_, &QLineEdit::returnPressed, this, [this, pick] { pick(view_->currentIndex()); });

        resize(std::max(picker->width(), 260), 380);
        const auto space = picker->screen()->availableGeometry();
        auto at = picker->mapToGlobal(QPoint(0, picker->height() + 2));
        at.setY(std::max(space.top(), std::min(at.y(), space.bottom() - height())));
        at.setX(std::max(space.left(), std::min(at.x(), space.right() - width())));
        move(at);
        edit_->setFocus();
        QFrame::show();
        show(filter_.index(current, 0)); // needs the final size
    }

protected:
    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (event->type() == QEvent::KeyPress)
            if (const int key = static_cast<QKeyEvent *>(event)->key();
                key == Qt::Key_Up || key == Qt::Key_Down || key == Qt::Key_PageUp || key == Qt::Key_PageDown)
            {
                QCoreApplication::sendEvent(view_, event);
                return true;
            }
        return QFrame::eventFilter(object, event);
    }

private:
    QStringListModel names_;
    QSortFilterProxyModel filter_;
    QLineEdit *edit_;
    QListView *view_;
};

} // namespace

NamePicker::NamePicker(QWidget *parent) : QPushButton(parent)
{
    setProperty("picker", true); // for the style sheet
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setFocusPolicy(Qt::TabFocus); // a click leaves the focus, and so the note keys, alone
    connect(this, &QPushButton::clicked, this, &NamePicker::open);
}

void NamePicker::setFullText(const QString &text)
{
    text_ = text;
    setAccessibleDescription(text);
    elide();
}

void NamePicker::setNames(const QStringList &names)
{
    names_ = names;
    update();
}

void NamePicker::setCurrent(int row)
{
    current_ = row;
}

QSize NamePicker::sizeHint() const
{
    return {160, QPushButton::sizeHint().height()};
}

QSize NamePicker::minimumSizeHint() const
{
    return {80, QPushButton::minimumSizeHint().height()};
}

void NamePicker::resizeEvent(QResizeEvent *event)
{
    QPushButton::resizeEvent(event);
    elide();
}

// With an arrow if there is a list to open.
void NamePicker::paintEvent(QPaintEvent *event)
{
    QPushButton::paintEvent(event);
    if (names_.isEmpty())
        return;
    QStyleOption arrow;
    arrow.initFrom(this);
    arrow.rect = QRect(width() - 20, 0, 12, height());
    QPainter painter(this);
    style()->drawPrimitive(QStyle::PE_IndicatorArrowDown, &arrow, &painter, this);
}

void NamePicker::elide()
{
    setText(fontMetrics().elidedText(text_, Qt::ElideRight, std::max(0, width() - 32)).replace('&', "&&"));
}

void NamePicker::open()
{
    if (names_.isEmpty())
        emit emptyClicked();
    else
        new Popup(names_, current_, this);
}
