#pragma once

#include "app_theme.h"

#include <QStringList>

class QLabel;
class QListWidget;
class QPushButton;

class SampleSearchFoldersDialog final : public app_theme::LiquidGlassDialog {
public:
    explicit SampleSearchFoldersDialog(QStringList folders, QWidget* parent = nullptr);

    QStringList folders() const;

private:
    void addFolder();
    void removeSelected();
    void updateState();

    QListWidget* folder_list_ = nullptr;
    QLabel* state_label_ = nullptr;
    QPushButton* remove_button_ = nullptr;
};
