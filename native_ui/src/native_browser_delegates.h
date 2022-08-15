#pragma once

#include <QStyledItemDelegate>

class MidiPatternTableModel;
class NativePreviewController;
class SampleTableModel;

// custom paint delegates: cards show waveform + preview button, tables show mini player roll
class SampleCardDelegate : public QStyledItemDelegate {
    Q_OBJECT

public:
    explicit SampleCardDelegate(const SampleTableModel* model, QObject* parent = nullptr);

    void setPreviewController(NativePreviewController* controller);
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override;
    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override;
    bool editorEvent(QEvent* event, QAbstractItemModel* model, const QStyleOptionViewItem& option, const QModelIndex& index) override;

signals:
    void previewClicked(int row, double startRatio);
    void detailsClicked(int row);

private:
    QString previewId(int row) const;

    const SampleTableModel* model_ = nullptr;
    NativePreviewController* controller_ = nullptr;
};

class SampleTablePreviewDelegate : public QStyledItemDelegate {
    Q_OBJECT

public:
    explicit SampleTablePreviewDelegate(const SampleTableModel* model, QObject* parent = nullptr);

    void setPreviewController(NativePreviewController* controller);
    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override;
    bool editorEvent(QEvent* event, QAbstractItemModel* model, const QStyleOptionViewItem& option, const QModelIndex& index) override;

signals:
    void previewClicked(int row, double startRatio);

private:
    QString previewId(int row) const;

    const SampleTableModel* model_ = nullptr;
    NativePreviewController* controller_ = nullptr;
};

class MidiPatternCardDelegate : public QStyledItemDelegate {
    Q_OBJECT

public:
    explicit MidiPatternCardDelegate(const MidiPatternTableModel* model, QObject* parent = nullptr);

    void setPreviewController(NativePreviewController* controller);
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override;
    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override;
    bool editorEvent(QEvent* event, QAbstractItemModel* model, const QStyleOptionViewItem& option, const QModelIndex& index) override;

signals:
    void previewClicked(int row, double startRatio);
    void detailsClicked(int row);

private:
    QString previewId(int row) const;

    const MidiPatternTableModel* model_ = nullptr;
    NativePreviewController* controller_ = nullptr;
};

class MidiPatternTablePreviewDelegate : public QStyledItemDelegate {
    Q_OBJECT

public:
    explicit MidiPatternTablePreviewDelegate(const MidiPatternTableModel* model, QObject* parent = nullptr);

    void setPreviewController(NativePreviewController* controller);
    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override;
    bool editorEvent(QEvent* event, QAbstractItemModel* model, const QStyleOptionViewItem& option, const QModelIndex& index) override;

signals:
    void previewClicked(int row, double startRatio);

private:
    QString previewId(int row) const;

    const MidiPatternTableModel* model_ = nullptr;
    NativePreviewController* controller_ = nullptr;
};
