// name_picker.hpp - button that shows a name and opens a long list of them with a search field.
#pragma once

#include <QPushButton>
#include <QStringList>

class NamePicker : public QPushButton {
    Q_OBJECT
public:
    explicit NamePicker(QWidget *parent = nullptr);
    void setFullText(const QString &text); // shortened to fit
    // What to choose from. With an empty list, a click is only reported.
    void setNames(const QStringList &names);
    void setCurrent(int row);
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

signals:
    void picked(int row);
    void emptyClicked();

protected:
    void resizeEvent(QResizeEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

private:
    QString text_;
    QStringList names_;
    int current_ = -1;

    void open();
    void elide();
};
