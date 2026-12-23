#include "editor/FileSearch.hpp"

#include "editor/FileIO.hpp"
#include "editor/TextCodec.hpp"
#include "editor/Workspace.hpp"

#include <algorithm>
#include <fstream>
#include <map>

#include <fnmatch.h>
#include <sys/stat.h>

namespace editor {

namespace {

/// Tramo que se conserva de una línea larga y cuánto de él precede a la primera coincidencia.
constexpr std::size_t kSnippetBytes = 240;
constexpr std::size_t kSnippetLead = 60;
constexpr std::size_t kSniffBytes = 8192;

bool keyOf(const fs::path &path, std::pair<std::uint64_t, std::uint64_t> &key)
{
    struct stat info;
    if (::stat(path.c_str(), &info) != 0)
        return false;
    key = {static_cast<std::uint64_t>(info.st_dev), static_cast<std::uint64_t>(info.st_ino)};
    return true;
}

bool excluded(const fs::path &name)
{
    return name == ".git" || name == "node_modules";
}

/// La máscara solo admite «*» y «?»: un «[» es parte del nombre, no una clase de fnmatch.
std::string literalBrackets(std::string_view pattern)
{
    std::string escaped;
    for (const char c : pattern)
        escaped += c == '[' ? std::string("[[]") : std::string(1, c);
    return escaped;
}

bool continuation(char byte)
{
    return (static_cast<unsigned char>(byte) & 0xC0) == 0x80;
}

bool isWithin(const fs::path &path, const fs::path &root)
{
    const auto end = std::mismatch(root.begin(), root.end(), path.begin(), path.end()).first;
    return end == root.end();
}

/// Mira solo el principio para no cargar entero un binario grande. Un archivo ilegible no cuenta como binario.
bool looksBinary(const fs::path &path)
{
    std::ifstream file(path, std::ios::binary);
    std::string head(kSniffBytes, '\0');
    file.read(head.data(), static_cast<std::streamsize>(head.size()));
    head.resize(static_cast<std::size_t>(file.gcount()));
    return head.find('\0') != std::string::npos && !TextCodec::detect(head).starts_with("UTF-16");
}

ContentRow rowFor(const std::string &text, int line, const std::vector<TextRange> &matches)
{
    std::size_t start = 0;
    std::size_t end = text.size();
    const auto first = static_cast<std::size_t>(matches.front().start.column);
    if (text.size() > kSnippetBytes) {
        start = first > kSnippetLead ? first - kSnippetLead : 0;
        while (start < first && continuation(text[start]))
            ++start;
        end = std::min(text.size(), start + kSnippetBytes);
        while (end < text.size() && end > start && continuation(text[end]))
            --end;
    }
    ContentRow row{line, text.substr(start, end - start), static_cast<int>(start), {}, {}, line,
                   matches.front().end.column};
    for (const TextRange &match : matches) {
        const auto from = static_cast<std::size_t>(match.start.column);
        if (from >= end)
            break;
        // Una coincidencia que rebasa el tramo se resalta hasta donde llega.
        row.ranges.emplace_back(match.start.column,
                                static_cast<int>(std::min(end, static_cast<std::size_t>(match.end.column))));
    }
    return row;
}

}

std::vector<std::string> fileExtensions(const std::vector<fs::path> &roots, const std::atomic_bool &cancelled,
                                        std::size_t maxFiles)
{
    std::map<std::string, std::size_t> counts;
    std::set<std::pair<std::uint64_t, std::uint64_t>> seen;
    std::deque<fs::path> folders(roots.begin(), roots.end());
    std::size_t files = 0;
    while (!folders.empty() && files < maxFiles && !cancelled.load()) {
        const fs::path folder = std::move(folders.front());
        folders.pop_front();
        std::pair<std::uint64_t, std::uint64_t> key;
        if (!keyOf(folder, key) || !seen.insert(key).second)
            continue;
        for (const Entry &entry : Workspace::readChildren(folder, cancelled).entries) {
            if (entry.directory) {
                if (!excluded(entry.path.filename()))
                    folders.push_back(entry.path);
                continue;
            }
            ++files;
            std::string extension = entry.path.extension().string();
            for (char &c : extension)
                c = c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
            // Una coma partiría la máscara en dos.
            if (extension.size() > 1 && extension.find(',') == std::string::npos)
                ++counts["*" + extension];
        }
    }
    std::vector<std::pair<std::string, std::size_t>> ordered(counts.begin(), counts.end());
    std::stable_sort(ordered.begin(), ordered.end(), [](const auto &a, const auto &b) { return a.second > b.second; });
    std::vector<std::string> extensions;
    for (auto &item : ordered)
        extensions.push_back(std::move(item.first));
    return extensions;
}

FileSearch::FileSearch(Request request, std::shared_ptr<const std::atomic_bool> cancelled)
    : m_roots(std::move(request.roots)), m_cancelled(std::move(cancelled)), m_maxRows(request.maxRows),
      m_unsaved(std::move(request.unsaved))
{
    for (std::size_t start = 0; start <= request.mask.size();) {
        const std::size_t comma = std::min(request.mask.find(',', start), request.mask.size());
        std::string_view item = std::string_view(request.mask).substr(start, comma - start);
        start = comma + 1;
        const auto first = item.find_first_not_of(" \t");
        if (first == std::string_view::npos)
            continue;
        item = item.substr(first, item.find_last_not_of(" \t") - first + 1);
        if (item.front() != '!')
            m_included.push_back(literalBrackets(item));
        else if (item.size() > 1)
            m_excluded.push_back(literalBrackets(item.substr(1)));
    }
    m_searcher = std::make_unique<Searcher>(request.pattern, request.options,
                                            [flag = m_cancelled] { return flag && flag->load(); });
    if (!m_searcher->valid()) {
        m_unsaved.clear();
        return;
    }
    for (std::size_t i = 0; i < m_roots.size(); ++i) {
        Key key;
        if (keyOf(m_roots[i], key) && m_seenFolders.insert(key).second)
            m_folders.push_back({m_roots[i], i});
    }
}

bool FileSearch::advance(std::size_t budget)
{
    const auto stopped = [this] { return m_cancelled && m_cancelled->load(); };
    for (std::size_t done = 0; done < budget && !stopped() && !complete(); ++done) {
        // Los archivos de una carpeta van antes que sus subcarpetas: los resultados empiezan antes.
        if (!m_files.empty()) {
            const Pending file = std::move(m_files.front());
            m_files.pop_front();
            searchFile(file);
        } else if (!m_folders.empty()) {
            const Pending folder = std::move(m_folders.front());
            m_folders.pop_front();
            readFolder(folder);
        } else {
            queueUnvisited();
        }
    }
    return !stopped() && complete();
}

std::vector<ContentFile> FileSearch::take()
{
    return std::exchange(m_found, {});
}

bool FileSearch::wanted(const fs::path &name) const
{
    const auto matches = [&name](const std::string &pattern) {
        return ::fnmatch(pattern.c_str(), name.c_str(), FNM_NOESCAPE | FNM_CASEFOLD) == 0;
    };
    return (m_included.empty() || std::any_of(m_included.begin(), m_included.end(), matches))
        && std::none_of(m_excluded.begin(), m_excluded.end(), matches);
}

bool FileSearch::insideRoots(const fs::path &path) const
{
    return std::any_of(m_roots.begin(), m_roots.end(),
                       [&path](const fs::path &root) { return isWithin(path, root); });
}

void FileSearch::readFolder(const Pending &folder)
{
    const std::atomic_bool never{false};
    const Listing listing = Workspace::readChildren(folder.path, m_cancelled ? *m_cancelled : never);
    if (listing.error) {
        if (listing.error != std::errc::operation_canceled)
            ++m_totals.unreadable;
        return;
    }
    for (const Entry &entry : listing.entries) {
        if (excluded(entry.path.filename()))
            continue;
        Key key;
        if (!keyOf(entry.path, key))
            continue;
        if (entry.directory) {
            if (m_seenFolders.insert(key).second)
                m_folders.push_back({entry.path, folder.root});
            continue;
        }
        if (!wanted(entry.path.filename()))
            continue;
        std::error_code ec;
        // Un enlace que sale de las carpetas pedidas queda fuera del alcance.
        if (fs::is_symlink(entry.path, ec) && !insideRoots(FileIO::key(entry.path, ec)))
            continue;
        if (m_seenFiles.insert(key).second)
            m_files.push_back({entry.path, folder.root});
    }
}

void FileSearch::searchFile(const Pending &file)
{
    std::error_code ec;
    const fs::path identity = FileIO::key(file.path, ec);
    const auto open = std::find_if(m_unsaved.begin(), m_unsaved.end(),
                                   [&identity](const UnsavedText &item) { return item.path == identity; });
    if (open != m_unsaved.end()) {
        const auto text = open->text;
        m_unsaved.erase(open);
        searchText(file, *text);
        return;
    }
    if (looksBinary(file.path)) {
        ++m_totals.binary;
        return;
    }
    const FileData data = FileIO::read(file.path, ec);
    if (ec) {
        ++(ec == FileError::Binary ? m_totals.binary : m_totals.unreadable);
        return;
    }
    TextBuffer text;
    text.setText(data.utf8);
    searchText(file, text);
}

void FileSearch::searchText(const Pending &file, const TextBuffer &text)
{
    ContentFile result{file.path, file.path.lexically_relative(m_roots[file.root]).string(), file.root, 0, 0, {}};
    try {
        // De varias líneas: una fila por coincidencia, con la parte que hay en su primera línea.
        if (m_searcher->multiline()) {
            for (const TextRange &match : m_searcher->matchesAcross(text, std::nullopt)) {
                ++result.matches;
                ++result.lines;
                if (m_totals.rows + result.rows.size() >= m_maxRows)
                    continue;
                const std::string &content = text.line(match.start.line);
                const TextPosition end{match.start.line, static_cast<int>(content.size())};
                ContentRow row = rowFor(content, match.start.line, {{match.start, end}});
                row.endLine = match.end.line;
                row.endColumn = match.end.column;
                result.rows.push_back(std::move(row));
            }
        }
        for (int line = 0; !m_searcher->multiline() && line < text.lineCount(); ++line) {
            const std::string &content = text.line(line);
            if (m_totals.rows + result.rows.size() >= m_maxRows) {
                const std::size_t count = m_searcher->countInLine(content, line);
                result.matches += count;
                result.lines += count ? 1 : 0;
                continue;
            }
            const auto matches = m_searcher->matchesInLine(content, line);
            if (matches.empty())
                continue;
            result.matches += matches.size();
            ++result.lines;
            result.rows.push_back(rowFor(content, line, matches));
        }
    } catch (const SearchCancelled &) {
        return;
    } catch (const SearchLimitExceeded &) {
        // Lo hallado antes de la línea costosa se conserva.
        ++m_totals.tooExpensive;
    }
    if (!result.matches)
        return;
    highlight(file.path, text, result.rows);
    m_totals.matches += result.matches;
    m_totals.lines += result.lines;
    m_totals.rows += result.rows.size();
    ++m_totals.files;
    m_found.push_back(std::move(result));
}

/// El resaltado necesita las líneas anteriores (comentarios, cadenas, bloques PHP): solo se hace aquí, con el
/// texto entero a mano, y solo en archivos con coincidencias.
void FileSearch::highlight(const fs::path &path, const TextBuffer &text, std::vector<ContentRow> &rows)
{
    Syntax syntax;
    syntax.setLanguage(Syntax::languageForExtension(path.extension().string()));
    for (ContentRow &row : rows) {
        const int end = row.snippetStart + static_cast<int>(row.snippet.size());
        for (SyntaxSpan span : syntax.spans(text, row.line)) {
            const int from = std::max(span.start, row.snippetStart);
            const int to = std::min(span.start + span.length, end);
            if (from < to)
                row.spans.push_back({from, to - from, span.style});
        }
        if (m_cancelled->load())
            return;
    }
}

/// Un documento modificado cuyo archivo ya no está en el disco sigue siendo parte de la carpeta.
void FileSearch::queueUnvisited()
{
    const std::vector<UnsavedText> pending = std::exchange(m_unsaved, {});
    for (const UnsavedText &item : pending) {
        std::error_code ec;
        if (fs::exists(item.path, ec) || !wanted(item.path.filename()))
            continue;
        for (std::size_t root = 0; root < m_roots.size(); ++root) {
            if (!isWithin(item.path, m_roots[root]))
                continue;
            const fs::path relative = item.path.lexically_relative(m_roots[root]);
            if (std::none_of(relative.begin(), relative.end(), excluded))
                searchText({item.path, root}, *item.text);
            break;
        }
    }
}

}
