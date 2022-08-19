#pragma once

#include "catalog_types.h"

#include "app_theme.h"

class QLabel;
class QTableWidget;

// modal dialog showing note summary + per-channel breakdown for a MIDI pattern
class MidiPatternDetailDialog : public app_theme::LiquidGlassDialog {
    Q_OBJECT

public:
    explicit MidiPatternDetailDialog(const session_atlas::catalog::MidiPatternRow& row, QWidget* parent = nullptr);

private:
    void buildUi(const session_atlas::catalog::MidiPatternRow& row);
    void fillSummary(const session_atlas::catalog::MidiPatternRow& row);
    void fillChannels(const session_atlas::catalog::MidiPatternRow& row);

    QLabel* title_label_ = nullptr;
    QTableWidget* summary_table_ = nullptr;
    QTableWidget* channels_table_ = nullptr;
};
