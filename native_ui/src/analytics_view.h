#pragma once

#include "catalog_types.h"

#include <QWidget>

#include <vector>

class BarChartWidget;
class QComboBox;
class QGridLayout;
class QLabel;
class QPushButton;
class QTableWidget;
class QTabWidget;
class QWidget;

// Overview tab + 6 ranked tabs, each with a bar chart and a table that toggle via view_mode_combo_
class AnalyticsView : public QWidget {
    Q_OBJECT

public:
    explicit AnalyticsView(QWidget* parent = nullptr);

    std::size_t limit() const;
    double tempoBucketSize() const;
    void setData(const session_atlas::catalog::CatalogStats& stats, const session_atlas::catalog::CatalogAnalytics& analytics);
    void clear();

signals:
    void refreshRequested();

private:
    void buildUi();
    void fillOverview(const session_atlas::catalog::CatalogStats& stats, const session_atlas::catalog::CatalogAnalytics& analytics);
    void fillUsageSection(BarChartWidget* chart, QTableWidget* table, QComboBox* limitCombo, const std::vector<session_atlas::catalog::UsageRecord>& records, const QString& nameHeader, std::size_t denominator);
    void fillIntegerSection(BarChartWidget* chart, QTableWidget* table, QComboBox* limitCombo, const std::vector<session_atlas::catalog::IntegerUsageRecord>& records, const QString& nameHeader, std::size_t denominator);
    void fillTempoSection(BarChartWidget* chart, QTableWidget* table, const std::vector<session_atlas::catalog::DoubleBucketRecord>& records, std::size_t denominator);
    void fillTimeSection(const session_atlas::catalog::CatalogStats& stats, const session_atlas::catalog::CatalogAnalytics& analytics);
    void updateViewMode();

    QPushButton* refresh_button_ = nullptr;
    QLabel* summary_label_ = nullptr;
    QTabWidget* tabs_ = nullptr;
    QComboBox* view_mode_combo_ = nullptr;
    QGridLayout* metrics_layout_ = nullptr;
    QWidget* overview_summary_widget_ = nullptr;
    QGridLayout* overview_sections_layout_ = nullptr;
    BarChartWidget* plugins_chart_ = nullptr;
    BarChartWidget* vendors_chart_ = nullptr;
    BarChartWidget* samples_chart_ = nullptr;
    BarChartWidget* versions_chart_ = nullptr;
    BarChartWidget* years_chart_ = nullptr;
    BarChartWidget* tempo_chart_ = nullptr;
    BarChartWidget* time_projects_chart_ = nullptr;
    BarChartWidget* time_years_chart_ = nullptr;
    QComboBox* plugins_limit_combo_ = nullptr;
    QComboBox* vendors_limit_combo_ = nullptr;
    QComboBox* samples_limit_combo_ = nullptr;
    QComboBox* versions_limit_combo_ = nullptr;
    QComboBox* years_limit_combo_ = nullptr;
    QComboBox* time_limit_combo_ = nullptr;
    QComboBox* tempo_bucket_combo_ = nullptr;
    QTableWidget* overview_table_ = nullptr;
    QTableWidget* plugins_table_ = nullptr;
    QTableWidget* vendors_table_ = nullptr;
    QTableWidget* samples_table_ = nullptr;
    QTableWidget* versions_table_ = nullptr;
    QTableWidget* years_table_ = nullptr;
    QTableWidget* tempo_table_ = nullptr;
    QTableWidget* time_projects_table_ = nullptr;
    QTableWidget* time_years_table_ = nullptr;
    QTableWidget* health_table_ = nullptr;
};
