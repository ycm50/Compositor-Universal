#pragma once
//
// Fuzzy matching for the command palette: the query's letters must appear in order, and a
// match that starts words — or the whole title — outranks one whose letters are scattered.
//
// The tiers are the original's: the whole phrase at the start of a word first, then every
// typed word starting a word, then the phrase inside the title, then the letters with their
// spaces removed, and last the letters scattered as an abbreviation ("gb" → Gaussian Blur).

#include <QString>
#include <QStringView>
#include <QVector>

#include <optional>

namespace comp {

/// A score for `query` against `title`; nothing when the letters do not all appear in order.
std::optional<int> fuzzyScore(QStringView query, QStringView title);

/// Which of `titles` to show, best first: the indices of the matches. Titles that tie keep
/// their order, so a menu's own ordering survives.
QVector<int> rankedMatches(QStringView query, const QVector<QString> &titles);

} // namespace comp
