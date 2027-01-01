// status_label.hpp - one line of text for the status bar.
#pragma once

#include <QLabel>

// A text that is too long is cut off; the tooltip has all of it.
class StatusLabel : public QLabel {
    Q_OBJECT
public:
    explicit StatusLabel(QWidget *parent = nullptr);
    void show(const QString &text);
    // In the warning colour, because it is at the edge of the window.
    void showProblem(const QString &text);
    bool isProblem() const
    {
        return problem_;
    }
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    bool problem_ = false;

    void set(const QString &text, bool problem);
};
