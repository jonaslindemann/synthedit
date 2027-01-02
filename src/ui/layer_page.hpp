// layer_page.hpp - editor page for E-mu's Proteus family: shows one of the four layers at a time.
#pragma once

#include <QAbstractButton>
#include <QButtonGroup>
#include <QStackedWidget>
#include <QTabBar>

#include "editor_page.hpp"
#include "stage_envelope_view.hpp"

class QGroupBox;

// Overview of one layer, to select it with.
class LayerCard : public QAbstractButton {
    Q_OBJECT
public:
    explicit LayerCard(int layer, QWidget *parent = nullptr);
    struct Content {
        bool used = false; // has an instrument
        QString instrument, volume, filter;
        StageEnvelope envelope; // of the volume
    };
    void setContent(const Content &content);
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    int number_;
    Content content_;
};

class LayerPage : public EditorPage {
    Q_OBJECT
public:
    explicit LayerPage(const synth::DeviceDescription &device, QWidget *parent = nullptr);
    void select(int layer); // 1-4

protected:
    void valueShown(const std::string &id) override;

private:
    static constexpr int kLayers = 4, kEnvelopes = 3;
    // The same section and envelope stay in view when another layer is selected.
    QTabBar *sections_;
    std::array<QStackedWidget *, kLayers> pages_{}; // the sections of a layer
    QStackedWidget *layers_;
    QButtonGroup *cards_;
    struct Layer {
        LayerCard *card = nullptr;
        QTabBar *envelopeTabs = nullptr;
        std::array<StageEnvelopeView *, kEnvelopes> envelopes{};
    };
    std::array<Layer, kLayers> parts_{};

    QWidget *buildSound(int layer);
    QGroupBox *buildEnvelopes(int layer);
    QWidget *buildEnvelope(int layer, int envelope);
    QGroupBox *buildLfo(const std::string &id, const QString &title);
    QWidget *buildRanges(int layer);
    QWidget *buildCords(int layer);
    StageEnvelope envelope(int layer, int envelope) const;
    void updateEnvelope(int layer, int envelope);
    void updateCard(int layer);
};
