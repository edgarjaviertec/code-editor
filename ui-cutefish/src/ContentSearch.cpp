#include "ContentSearch.h"

#include "base/i18n.h"

#include <chrono>
#include <iterator>
#include <utility>

namespace i18n = cutefish::i18n;
using i18n::tr;

namespace {

// Cuánto se juntan las filas antes de entregarlas. La primera tanda sale en cuanto existe.
constexpr std::chrono::milliseconds kBatch{50};

}

bool ContentMatch::stillMatches(const std::string &line) const
{
    if (row.ranges.empty())
        return false;
    const auto [start, end] = row.ranges.front();
    const int inSnippet = start - row.snippetStart;
    const int length = end - start;
    return inSnippet >= 0 && length > 0 && end <= static_cast<int>(line.size())
        && inSnippet + length <= static_cast<int>(row.snippet.size())
        && line.compare(start, length, row.snippet, inSnippet, length) == 0;
}

ContentSearch::ContentSearch(editor::FileSearch::Request request, Batch onBatch)
    : m_search(std::make_shared<editor::FileSearch>(std::move(request), m_cancelled)), m_onBatch(std::move(onBatch))
{
}

ContentSearch::~ContentSearch()
{
    *m_alive = false;
    m_cancelled->store(true);
}

void ContentSearch::step(bool delivered)
{
    m_job = cutefish::base::runInThread(
        [search = m_search, cancelled = m_cancelled, delivered] {
            const auto start = std::chrono::steady_clock::now();
            Result result;
            do {
                result.done = search->advance(1);
                for (editor::ContentFile &file : search->take()) {
                    result.files.push_back(file.path);
                    for (editor::ContentRow &row : file.rows)
                        result.rows.push_back({file.path, file.relative, std::move(row)});
                }
            } while (!result.done && !cancelled->load() && (delivered || result.rows.empty())
                     && std::chrono::steady_clock::now() - start < kBatch);
            result.totals = search->totals();
            return result;
        },
        [this, delivered](Result result) {
            const bool any = delivered || !result.rows.empty();
            const bool done = result.done;
            const auto alive = m_alive;
            // Copia: la entrega puede destruir este objeto y, con él, la función que se está ejecutando.
            const Batch deliver = m_onBatch;
            m_files.insert(m_files.end(), result.files.begin(), result.files.end());
            deliver(std::move(result.rows), result.totals, done);
            if (*alive && !done)
                step(any);
        });
}

std::string contentSummary(const editor::ContentTotals &totals)
{
    if (totals.matches == 0)
        return tr("No results");
    std::string text = i18n::trn("1 match", "{n} matches", totals.matches) + " "
        + i18n::trn("in 1 file", "in {n} files", totals.files);
    if (totals.rows < totals.lines)
        text += " · " + i18n::format(tr("showing {shown} of {total} lines"),
                                     {{"shown", std::to_string(totals.rows)}, {"total", std::to_string(totals.lines)}});
    if (totals.tooExpensive > 0)
        text += std::string(" · ") + std::string(tr("partial"));
    return text;
}
