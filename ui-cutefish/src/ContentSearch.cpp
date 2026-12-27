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

void ContentSearch::resume()
{
    m_stop = false;
    m_paused = false;
    // Con un tramo en vuelo basta: encadenará el siguiente al entregar.
    if (m_running)
        return;
    m_search->resume();
    step(true);
}

void ContentSearch::step(bool delivered)
{
    m_running = true;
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
            } while (!result.done && !search->paused() && !cancelled->load() && (delivered || result.rows.empty())
                     && std::chrono::steady_clock::now() - start < kBatch);
            result.totals = search->totals();
            result.paused = search->paused();
            return result;
        },
        [this, delivered](Result result) {
            const bool any = delivered || !result.rows.empty();
            const bool done = result.done;
            const bool paused = result.paused;
            m_running = false;
            m_paused = paused || m_stop;
            const auto alive = m_alive;
            // Copia: la entrega puede destruir este objeto y, con él, la función que se está ejecutando.
            const Batch deliver = m_onBatch;
            m_files.insert(m_files.end(), result.files.begin(), result.files.end());
            deliver(std::move(result.rows), result.totals, done, paused);
            // La entrega puede haber reanudado o destruido la búsqueda.
            if (*alive && !done && !paused && !m_stop && !m_running)
                step(any);
        });
}

std::string contentSummary(const editor::ContentTotals &totals, bool more, bool brief)
{
    if (totals.matches == 0)
        return tr("No results");
    const auto plus = [](std::string_view text, std::size_t n) {
        return i18n::format(text, {{"n", std::to_string(n)}});
    };
    // «tr» va en cada texto: así lo encuentra quien extrae las traducciones.
    std::string text = brief
        ? i18n::format(tr("{matches} in {files}"), {{"matches", std::to_string(totals.matches) + (more ? "+" : "")},
                                                    {"files", std::to_string(totals.files) + (more ? "+" : "")}})
        : more
        ? plus(tr("{n}+ matches"), totals.matches) + " " + plus(tr("in {n}+ files"), totals.files)
        : i18n::trn("1 match", "{n} matches", totals.matches) + " " + i18n::trn("in 1 file", "in {n} files", totals.files);
    if (totals.tooExpensive > 0)
        text += std::string(" · ") + std::string(tr("partial"));
    return text;
}
