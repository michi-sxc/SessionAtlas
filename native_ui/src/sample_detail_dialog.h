#pragma once

#include "catalog_types.h"

#include "app_theme.h"

class QLabel;
class QTableWidget;

// sample row detail, no extra db roundtrip
class SampleDetailDialog : public app_theme::LiquidGlassDialog {
    Q_OBJECT

public:
    explicit SampleDetailDialog(const session_atlas::catalog::SampleRow& row, QWidget* parent = nullptr);

private:
    void buildUi(const session_atlas::catalog::SampleRow& row);
    void fillSummary(const session_atlas::catalog::SampleRow& row);

    QLabel* title_label_ = nullptr;
    QTableWidget* summary_table_ = nullptr;
};
