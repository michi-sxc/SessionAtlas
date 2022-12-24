#include "row_highlight_delegate.h"

#include "app_theme.h"

#include <QAbstractItemView>
#include <QAbstractItemModel>
#include <QApplication>
#include <QColor>
#include <QCursor>
#include <QEvent>
#include <QHeaderView>
#include <QMouseEvent>
#include <QPainter>
#include <QPersistentModelIndex>
#include <QScrollBar>
#include <QStyledItemDelegate>
#include <QStyle>
#include <QTableView>
#include <QTableWidget>
#include <QTimer>

#include <algorithm>
#include <vector>

namespace {

constexpr auto kColumnsAutoSizedProperty = "_sessionAtlasColumnsAutoSized";
constexpr auto kColumnsFittingProperty = "_sessionAtlasColumnsFitting";
constexpr auto kManualColumnSizingProperty = "_sessionAtlasManualColumnSizing";
constexpr auto kPrimaryColumnProperty = "_sessionAtlasPrimaryColumn";

void constrainColumnsToViewport(QTableView* table, int protectedSection) {
    if (!table || !table->model() || !table->horizontalHeader() || !table->viewport()
        || table->property(kColumnsFittingProperty).toBool()) {
        return;
    }

    auto* header = table->horizontalHeader();
    const int targetWidth = std::max(1, table->viewport()->width() - 2);
    int overflow = header->length() - targetWidth;
    if (overflow <= 0) {
        return;
    }

    // kColumnsFittingProperty blocks re-entry: resizeSection triggers sectionResized which calls this again
    table->setProperty(kColumnsFittingProperty, true);
    const bool stretchLast = header->stretchLastSection();
    header->setStretchLastSection(false);
    const auto shrinkSection = [&](int section, int requested) {
        if (section < 0 || section >= table->model()->columnCount() || header->isSectionHidden(section)) {
            return 0;
        }
        const int capacity = header->sectionSize(section) - header->minimumSectionSize();
        const int shrink = std::clamp(requested, 0, std::max(0, capacity));
        if (shrink > 0) {
            header->resizeSection(section, header->sectionSize(section) - shrink);
        }
        return shrink;
    };

    for (int section = table->model()->columnCount() - 1; section >= 0 && overflow > 0; --section) {
        if (section == protectedSection) {
            continue;
        }
        overflow -= shrinkSection(section, overflow);
    }
    if (overflow > 0) {
        shrinkSection(protectedSection, overflow);
    }
    header->setStretchLastSection(stretchLast);
    table->setProperty(kColumnsFittingProperty, false);
}

void autoSizeColumnsOnce(QTableView* table) {
    if (!table || !table->model() || !table->horizontalHeader() || table->property(kColumnsAutoSizedProperty).toBool()) {
        return;
    }
    if (table->model()->rowCount() <= 0 || table->model()->columnCount() <= 0) {
        return;
    }

    auto* header = table->horizontalHeader();
    table->setProperty(kColumnsFittingProperty, true);
    header->setStretchLastSection(false);
    header->setSectionResizeMode(QHeaderView::Interactive);
    table->resizeColumnsToContents();

    const int viewportWidth = table->viewport() ? table->viewport()->width() : table->width();
    const int targetWidth = std::max(header->minimumSectionSize(), viewportWidth - 2);
    // Secondary text columns stay readable without crowding out the primary one
    const int secondaryCap = std::clamp(viewportWidth / 5, 140, 340);
    const int primaryFloor = 180;

    std::vector<int> sections;
    std::vector<int> widths;
    std::vector<int> comfortable;
    std::vector<int> floors;
    int primary = table->property(kPrimaryColumnProperty).isValid() ? table->property(kPrimaryColumnProperty).toInt() : -1;
    int widest = 0;
    for (int section = 0; section < table->model()->columnCount(); ++section) {
        if (header->isSectionHidden(section)) {
            continue;
        }
        // Label plus room for the sort indicator
        const auto label = table->model()->headerData(section, Qt::Horizontal, Qt::DisplayRole).toString();
        const int headerWidth = header->fontMetrics().horizontalAdvance(label) + 34;
        const int natural = std::max({header->sectionSize(section) + 12, headerWidth, header->minimumSectionSize()});
        const int hardFloor = std::max(header->minimumSectionSize(), std::min(headerWidth, natural));
        sections.push_back(section);
        widths.push_back(natural);
        // Short values (numbers, dates, statuses) never elide; long text keeps a readable width
        floors.push_back(natural <= 150 ? natural : hardFloor);
        comfortable.push_back(natural <= 150 ? natural : std::max(hardFloor, std::min(natural, 160)));
        if (primary < 0 && natural > widest) {
            widest = natural;
        }
    }
    if (primary < 0 || std::find(sections.begin(), sections.end(), primary) == sections.end()) {
        primary = -1;
        for (std::size_t i = 0; i < sections.size(); ++i) {
            if (widths[i] == widest) {
                primary = sections[i];
                break;
            }
        }
    }

    int total = 0;
    for (std::size_t i = 0; i < sections.size(); ++i) {
        if (sections[i] != primary) {
            widths[i] = std::min(widths[i], std::max(secondaryCap, comfortable[i]));
        } else {
            floors[i] = comfortable[i] = std::min(widths[i], primaryFloor);
        }
        total += widths[i];
    }

    // Shrink in stages: secondaries to comfortable, then the primary, then secondaries to their floors
    const auto shrinkStage = [&](bool primaryStage, const std::vector<int>& limits) {
        while (total > targetWidth) {
            int pick = -1;
            for (std::size_t i = 0; i < sections.size(); ++i) {
                if ((sections[i] == primary) != primaryStage || widths[i] <= limits[i]) {
                    continue;
                }
                if (pick < 0 || widths[i] > widths[static_cast<std::size_t>(pick)]) {
                    pick = static_cast<int>(i);
                }
            }
            if (pick < 0) {
                return;
            }
            const auto index = static_cast<std::size_t>(pick);
            const int shrink = std::min(total - targetWidth, widths[index] - limits[index]);
            widths[index] -= shrink;
            total -= shrink;
        }
    };
    shrinkStage(false, comfortable);
    shrinkStage(true, floors);
    shrinkStage(false, floors);
    for (std::size_t i = 0; i < sections.size(); ++i) {
        if (sections[i] == primary && total < targetWidth) {
            widths[i] += targetWidth - total;
            total = targetWidth;
        }
        header->resizeSection(sections[i], widths[i]);
    }
    if (primary >= 0) {
        header->setSectionResizeMode(primary, QHeaderView::Stretch);
    } else {
        header->setStretchLastSection(true);
    }
    table->setProperty(kColumnsFittingProperty, false);
    table->setProperty(kColumnsAutoSizedProperty, true);
}

void scheduleAutoSizeColumns(QTableView* table) {
    // defer: model may not be fully populated yet, autosize too early gets wrong widths
    QTimer::singleShot(0, table, [table]() {
        autoSizeColumnsOnce(table);
    });
}

}  // namespace

class ContinuousRowHoverFilter : public QObject {
public:
    explicit ContinuousRowHoverFilter(QTableView* table) : QObject(table), table_(table) {}

    int hoveredRow() const {
        return hovered_row_;
    }

    void scheduleCursorSync() {
        // wheel can swap rows under a parked cursor
        QTimer::singleShot(0, this, [this]() {
            if (!table_ || !table_->viewport()) {
                return;
            }
            const auto pos = table_->viewport()->mapFromGlobal(QCursor::pos());
            setHoveredIndex(table_->viewport()->rect().contains(pos) ? table_->indexAt(pos) : QModelIndex{});
        });
    }

    bool eventFilter(QObject* watched, QEvent* event) override {
        if (!table_ || watched != table_->viewport()) {
            return QObject::eventFilter(watched, event);
        }

        if (event->type() == QEvent::MouseMove) {
            const auto* mouseEvent = static_cast<QMouseEvent*>(event);
            setHoveredIndex(table_->indexAt(mouseEvent->pos()));
        } else if (event->type() == QEvent::Leave) {
            setHoveredIndex({});
        }
        return QObject::eventFilter(watched, event);
    }

private:
    void setHoveredIndex(const QModelIndex& index) {
        const int row = index.isValid() ? index.row() : -1;
        if (hovered_row_ == row) {
            return;
        }

        const auto previous = hovered_row_;
        hovered_row_ = row;
        // repaint both old and new rows entirely - default Qt only highlights the cell under the cursor
        updateRow(previous);
        updateRow(hovered_row_);
    }

    void updateRow(int row) {
        if (!table_ || !table_->model() || row < 0) {
            return;
        }
        for (int column = 0; column < table_->model()->columnCount(); ++column) {
            const auto rect = table_->visualRect(table_->model()->index(row, column));
            if (rect.isValid()) {
                table_->viewport()->update(rect);
            }
        }
    }

    QTableView* table_ = nullptr;
    int hovered_row_ = -1;
};

class ContinuousRowDelegate : public QStyledItemDelegate {
public:
    ContinuousRowDelegate(const QTableView* table, const ContinuousRowHoverFilter* hoverFilter, QObject* parent)
        : QStyledItemDelegate(parent), table_(table), hover_filter_(hoverFilter) {}

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        QStyleOptionViewItem opt(option);
        initStyleOption(&opt, index);

        const bool selected = (opt.state & QStyle::State_Selected)
            || (table_ && table_->selectionModel() && table_->selectionModel()->rowIntersectsSelection(index.row(), {}));
        const bool hovered = hover_filter_ && index.row() == hover_filter_->hoveredRow();
        // custom row hover owns this, never let Qt fall back to one cell
        opt.state &= ~QStyle::State_MouseOver;
        opt.state &= ~QStyle::State_HasFocus;
        if (selected || hovered) {
            const auto background = selected ? app_theme::color(app_theme::ColorRole::Selection) : app_theme::color(app_theme::ColorRole::TableHover);
            painter->fillRect(opt.rect, background);
            // strip this before calling the style or it draws on top of ours
            opt.state &= ~QStyle::State_Selected;
            opt.features.setFlag(QStyleOptionViewItem::Alternate, false);
            opt.backgroundBrush = Qt::NoBrush;
            if (selected) {
                const auto textColor = opt.palette.color(QPalette::HighlightedText);
                opt.palette.setColor(QPalette::Text, textColor);
                opt.palette.setColor(QPalette::WindowText, textColor);
            }
        }

        auto* style = opt.widget ? opt.widget->style() : QApplication::style();
        style->drawControl(QStyle::CE_ItemViewItem, &opt, painter, opt.widget);
    }

private:
    const QTableView* table_ = nullptr;
    const ContinuousRowHoverFilter* hover_filter_ = nullptr;
};

void applyFastTableDefaults(QTableView* table) {
    const bool manualColumnSizing = table->property(kManualColumnSizingProperty).toBool();

    table->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    table->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    table->setWordWrap(false);
    table->setTextElideMode(Qt::ElideMiddle);
    table->setShowGrid(false);

    if (auto* vertical = table->verticalHeader()) {
        vertical->setVisible(false);
        vertical->setDefaultSectionSize(30);
        vertical->setMinimumSectionSize(24);
        vertical->setSectionResizeMode(QHeaderView::Fixed);
    }

    if (auto* horizontal = table->horizontalHeader()) {
        horizontal->setMinimumSectionSize(68);
        horizontal->setResizeContentsPrecision(100);
        horizontal->setStretchLastSection(true);
        horizontal->setSectionResizeMode(QHeaderView::Interactive);
        horizontal->setCascadingSectionResizes(true);
        horizontal->setSectionsMovable(false);
        if (!manualColumnSizing) {
            QObject::connect(horizontal, &QHeaderView::sectionResized, table, [table](int section) {
                constrainColumnsToViewport(table, section);
            });
        }
    }

    if (!manualColumnSizing && table->model()) {
        auto* model = table->model();
        QObject::connect(model, &QAbstractItemModel::modelReset, table, [table]() {
            table->setProperty(kColumnsAutoSizedProperty, false);
            scheduleAutoSizeColumns(table);
        });
        // Item widgets fill via row inserts, not resets; size once per fresh fill
        QObject::connect(model, &QAbstractItemModel::rowsInserted, table, [table]() {
            scheduleAutoSizeColumns(table);
        });
        QObject::connect(model, &QAbstractItemModel::rowsRemoved, table, [table]() {
            if (table->model() && table->model()->rowCount() == 0) {
                table->setProperty(kColumnsAutoSizedProperty, false);
            }
        });
        scheduleAutoSizeColumns(table);
    }
}

void installContinuousRowHighlighting(QTableView* table) {
    if (!table || !table->viewport()) {
        return;
    }

    applyFastTableDefaults(table);
    auto* hoverFilter = new ContinuousRowHoverFilter(table);
    table->viewport()->installEventFilter(hoverFilter);
    table->setMouseTracking(true);
    table->viewport()->setMouseTracking(true);
    table->setItemDelegate(new ContinuousRowDelegate(table, hoverFilter, table));
    if (table->verticalScrollBar()) {
        QObject::connect(table->verticalScrollBar(), &QScrollBar::valueChanged, hoverFilter, [hoverFilter]() {
            hoverFilter->scheduleCursorSync();
        });
    }
    if (table->horizontalScrollBar()) {
        QObject::connect(table->horizontalScrollBar(), &QScrollBar::valueChanged, hoverFilter, [hoverFilter]() {
            hoverFilter->scheduleCursorSync();
        });
    }
    if (table->selectionModel()) {
        QObject::connect(table->selectionModel(), &QItemSelectionModel::selectionChanged, table->viewport(), qOverload<>(&QWidget::update));
    }
}

void installContinuousRowHighlighting(QTableWidget* table) {
    installContinuousRowHighlighting(static_cast<QTableView*>(table));
}

void setPrimaryColumn(QTableView* table, int section) {
    if (table) {
        table->setProperty(kPrimaryColumnProperty, section);
        table->setProperty(kColumnsAutoSizedProperty, false);
        scheduleAutoSizeColumns(table);
    }
}
