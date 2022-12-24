#pragma once

class QTableView;
class QTableWidget;

// paints full-row hover highlights instead of Qt's default single-cell hover
void installContinuousRowHighlighting(QTableView* table);
void installContinuousRowHighlighting(QTableWidget* table);

// The primary column absorbs spare width and is the last to shrink; defaults to the widest content
void setPrimaryColumn(QTableView* table, int section);
