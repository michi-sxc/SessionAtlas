#include "sample_search_folders_dialog.h"

#include <QAbstractItemView>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

namespace {

QString normalizedFolder(const QString& folder) {
    if (folder.trimmed().isEmpty()) {
        return {};
    }
    return QDir::cleanPath(QFileInfo(folder).absoluteFilePath());
}

}

SampleSearchFoldersDialog::SampleSearchFoldersDialog(QStringList folders, QWidget* parent)
    : app_theme::LiquidGlassDialog(parent) {
    setTitle(QStringLiteral("Sample Search Folders"));
    resize(720, 430);

    auto* intro = new QLabel(
        QStringLiteral("Session Atlas searches these folders recursively when Refresh Health runs. "
                       "Unique relocated samples become Found; unmatched samples become Missing only after every folder was searched."),
        this);
    intro->setWordWrap(true);
    contentLayout()->addWidget(intro);

    folder_list_ = new QListWidget(this);
    folder_list_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    folder_list_->setAlternatingRowColors(true);
    for (const auto& folder : folders) {
        const auto normalized = normalizedFolder(folder);
        if (normalized.isEmpty()) {
            continue;
        }
        bool duplicate = false;
        for (int row = 0; row < folder_list_->count(); ++row) {
            duplicate = folder_list_->item(row)->text().compare(normalized, Qt::CaseInsensitive) == 0;
            if (duplicate) {
                break;
            }
        }
        if (!duplicate) {
            auto* item = new QListWidgetItem(normalized, folder_list_);
            item->setToolTip(normalized);
        }
    }
    contentLayout()->addWidget(folder_list_, 1);

    auto* controls = new QHBoxLayout();
    auto* addButton = new QPushButton(QStringLiteral("Add Folder"), this);
    remove_button_ = new QPushButton(QStringLiteral("Remove Selected"), this);
    controls->addWidget(addButton);
    controls->addWidget(remove_button_);
    controls->addStretch(1);
    contentLayout()->addLayout(controls);

    state_label_ = new QLabel(this);
    state_label_->setWordWrap(true);
    contentLayout()->addWidget(state_label_);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
    contentLayout()->addWidget(buttons);

    connect(addButton, &QPushButton::clicked, this, [this]() { addFolder(); });
    connect(remove_button_, &QPushButton::clicked, this, [this]() { removeSelected(); });
    connect(folder_list_, &QListWidget::itemSelectionChanged, this, [this]() { updateState(); });
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    updateState();
}

QStringList SampleSearchFoldersDialog::folders() const {
    QStringList result;
    result.reserve(folder_list_->count());
    for (int row = 0; row < folder_list_->count(); ++row) {
        result.push_back(folder_list_->item(row)->text());
    }
    return result;
}

void SampleSearchFoldersDialog::addFolder() {
    const auto folder = normalizedFolder(QFileDialog::getExistingDirectory(this, QStringLiteral("Add sample search folder")));
    if (folder.isEmpty()) {
        return;
    }
    for (int row = 0; row < folder_list_->count(); ++row) {
        auto* item = folder_list_->item(row);
        if (item->text().compare(folder, Qt::CaseInsensitive) == 0) {
            folder_list_->setCurrentItem(item);
            return;
        }
    }
    auto* item = new QListWidgetItem(folder, folder_list_);
    item->setToolTip(folder);
    folder_list_->setCurrentItem(item);
    updateState();
}

void SampleSearchFoldersDialog::removeSelected() {
    const auto selected = folder_list_->selectedItems();
    for (auto* item : selected) {
        delete folder_list_->takeItem(folder_list_->row(item));
    }
    updateState();
}

void SampleSearchFoldersDialog::updateState() {
    remove_button_->setEnabled(!folder_list_->selectedItems().isEmpty());
    if (folder_list_->count() == 0) {
        state_label_->setText(QStringLiteral("No search folders configured. Missing sample paths stay Unverified."));
        return;
    }
    int unavailable = 0;
    for (int row = 0; row < folder_list_->count(); ++row) {
        unavailable += QFileInfo(folder_list_->item(row)->text()).isDir() ? 0 : 1;
    }
    state_label_->setText(unavailable == 0
                              ? QStringLiteral("Saving starts a health refresh and builds one shared filename index.")
                              : QStringLiteral("%1 folder(s) are unavailable. Missing paths stay Unverified until every folder can be searched.")
                                    .arg(unavailable));
}
