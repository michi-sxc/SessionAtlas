#pragma once

#include <QComboBox>
#include <QHash>
#include <QLineEdit>
#include <QSignalBlocker>
#include <QString>
#include <QVector>

#include <algorithm>

namespace session_atlas::ui {

// header-only Qt combo helpers - no cpp file needed
struct CountedSuggestion {
    QString value;
    int count = 0;
};

inline QString countedLabel(const QString& value, int count) {
    return QStringLiteral("%1 (%2)").arg(value).arg(count);
}

inline bool countSuffixStartsAt(const QString& value, qsizetype index) {
    if (index <= 0 || !value.endsWith(QLatin1Char(')'))) {
        return false;
    }
    const auto digits = value.mid(index + 2, value.size() - index - 3);
    if (digits.isEmpty()) {
        return false;
    }
    for (const auto ch : digits) {
        if (!ch.isDigit()) {
            return false;
        }
    }
    return true;
}

inline QString comboFilterText(const QComboBox* combo) {
    if (!combo) {
        return {};
    }
    auto value = combo->currentText().trimmed();
    const auto index = combo->currentIndex();
    // Dropdown labels include counts; queries need the raw itemData value
    if (index >= 0) {
        const auto data = combo->itemData(index).toString().trimmed();
        if (!data.isEmpty() && (value == data || value == combo->itemText(index).trimmed())) {
            return data;
        }
    }
    const auto suffix = value.lastIndexOf(QStringLiteral(" ("));
    if (countSuffixStartsAt(value, suffix)) {
        value = value.left(suffix).trimmed();
    }
    return value;
}

inline QComboBox* makeFilterCombo(QWidget* parent, const QString& placeholder, int minContentsLength = 12) {
    auto* combo = new QComboBox(parent);
    combo->setEditable(true);
    combo->setInsertPolicy(QComboBox::NoInsert);
    combo->setMaxVisibleItems(14);
    combo->setMinimumContentsLength(minContentsLength);
    combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    combo->lineEdit()->setPlaceholderText(placeholder);
    combo->lineEdit()->setClearButtonEnabled(false);
    return combo;
}

inline void addSuggestion(QHash<QString, int>& counts, const QString& value, int increment = 1) {
    const auto trimmed = value.trimmed();
    if (trimmed.size() < 2) {
        return;
    }
    counts[trimmed] += std::max(1, increment);
}

inline QVector<CountedSuggestion> suggestionsFromCounts(const QHash<QString, int>& counts) {
    QVector<CountedSuggestion> suggestions;
    suggestions.reserve(counts.size());
    for (auto it = counts.cbegin(); it != counts.cend(); ++it) {
        suggestions.push_back({it.key(), it.value()});
    }
    return suggestions;
}

inline void setComboSuggestions(QComboBox* combo, QVector<CountedSuggestion> suggestions, int limit = 160) {
    if (!combo) {
        return;
    }

    std::sort(suggestions.begin(), suggestions.end(), [](const CountedSuggestion& left, const CountedSuggestion& right) {
        if (left.count != right.count) {
            return left.count > right.count;
        }
        return left.value.localeAwareCompare(right.value) < 0;
    });

    const auto current = comboFilterText(combo);
    const QSignalBlocker comboBlocker(combo);
    const QSignalBlocker lineBlocker(combo->lineEdit());
    combo->clear();
    int added = 0;
    for (const auto& suggestion : suggestions) {
        const auto value = suggestion.value.trimmed();
        if (value.isEmpty()) {
            continue;
        }
        combo->addItem(countedLabel(value, std::max(1, suggestion.count)), value);
        if (++added >= limit) {
            break;
        }
    }
    combo->setEditText(current);
}

inline void setComboSuggestions(QComboBox* combo, const QHash<QString, int>& counts, int limit = 160) {
    setComboSuggestions(combo, suggestionsFromCounts(counts), limit);
}

}  // namespace session_atlas::ui
