#include "Search.h"

#include <QVector>

#include <algorithm>

namespace comp {
namespace {

bool isWordStart(QChar character)
{
    return !(character.isLetterOrNumber());
}

/// Whether `words`, in order, each start a word of `title`.
bool wordsStartWords(const QStringList &words, const QString &title)
{
    int from = 0;
    for (const QString &word : words) {
        bool found = false;
        int index = from;
        while (index <= title.size() - word.size()) {
            const int at = int(title.indexOf(word, index, Qt::CaseInsensitive));
            if (at < 0)
                break;
            if (at == 0 || isWordStart(title.at(at - 1))) {
                from = at + word.size();
                found = true;
                break;
            }
            index = at + 1;
        }
        if (!found)
            return false;
    }
    return true;
}

} // namespace

std::optional<int> fuzzyScore(QStringView query, QStringView title)
{
    QString wanted;
    for (const QChar character : query) {
        if (!character.isSpace())
            wanted.append(character.toLower());
    }
    if (wanted.isEmpty())
        return 0;

    const QString lower = title.toString().toLower();
    int total = 0;
    int from = 0;
    int previous = -2;
    for (const QChar character : std::as_const(wanted)) {
        const int found = int(lower.indexOf(character, from));
        if (found < 0)
            return std::nullopt;
        const bool started = found == 0 || isWordStart(lower.at(found - 1));
        total += 1 + (started ? 8 : 0) + (found == previous + 1 ? 5 : 0);
        previous = found;
        from = found + 1;
    }

    const QString phrase = query.toString().trimmed().toLower();
    const QStringList words = phrase.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    int tier = 1;
    if (wordsStartWords({phrase}, lower))
        tier = 5;
    else if (words.size() > 1 && wordsStartWords(words, lower))
        tier = 4;
    else if (lower.contains(phrase))
        tier = 3;
    else if (lower.contains(wanted))
        tier = 2;

    // A clearly shorter title is the likelier one; scattered letters are ranked by how well
    // they fall instead.
    return tier * 1'000'000 + (tier == 1 ? total * 100 : 0) - int(lower.size()) / 4;
}

QVector<int> rankedMatches(QStringView query, const QVector<QString> &titles)
{
    struct Ranked {
        int index;
        int score;
    };
    QVector<Ranked> matches;
    for (int index = 0; index < titles.size(); ++index) {
        if (const auto score = fuzzyScore(query, titles.at(index)))
            matches.push_back({index, *score});
    }
    std::stable_sort(matches.begin(), matches.end(), [](const Ranked &first, const Ranked &second) {
        return first.score > second.score;
    });
    QVector<int> result;
    result.reserve(matches.size());
    for (const Ranked &match : std::as_const(matches))
        result.push_back(match.index);
    return result;
}

} // namespace comp
