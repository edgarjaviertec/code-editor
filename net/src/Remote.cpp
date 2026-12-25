#include "Backends.hpp"

#include <algorithm>
#include <charconv>
#include <condition_variable>
#include <ctime>
#include <deque>
#include <mutex>
#include <thread>
#include <utility>

namespace editor::remote {

bool validName(std::string_view name)
{
    return !name.empty() && name != "." && name != ".."
        && name.find_first_of(std::string_view("/\r\n\0", 4)) == std::string_view::npos;
}

bool validPath(std::string_view path)
{
    return !path.empty() && path.front() == '/'
        && path.find_first_of(std::string_view("\r\n\0", 3)) == std::string_view::npos;
}

std::string joinPath(std::string_view directory, std::string_view name)
{
    std::string path(directory);
    if (path.empty() || path.back() != '/')
        path += '/';
    return path += name;
}

std::string parentPath(std::string_view path)
{
    while (path.size() > 1 && path.back() == '/')
        path.remove_suffix(1);
    const std::size_t slash = path.rfind('/');
    return std::string(slash == 0 || slash == std::string_view::npos ? "/" : path.substr(0, slash));
}

std::string fileName(std::string_view path)
{
    while (path.size() > 1 && path.back() == '/')
        path.remove_suffix(1);
    return std::string(path.substr(path.rfind('/') + 1));
}

namespace {

std::optional<std::uint64_t> number(std::string_view text, int base = 10)
{
    std::uint64_t value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value, base);
    if (error != std::errc() || end != text.data() + text.size())
        return std::nullopt;
    return value;
}

std::string lower(std::string_view text)
{
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return std::tolower(c); });
    return out;
}

/// AAAAMMDDHHMMSS, en UTC (RFC 3659).
std::optional<std::int64_t> timestamp(std::string_view text)
{
    if (text.size() < 14)
        return std::nullopt;
    const auto part = [&](std::size_t from, std::size_t length) {
        return number(text.substr(from, length));
    };
    const auto year = part(0, 4), month = part(4, 2), day = part(6, 2);
    const auto hour = part(8, 2), minute = part(10, 2), second = part(12, 2);
    if (!year || !month || !day || !hour || !minute || !second)
        return std::nullopt;
    std::tm time{};
    time.tm_year = static_cast<int>(*year) - 1900;
    time.tm_mon = static_cast<int>(*month) - 1;
    time.tm_mday = static_cast<int>(*day);
    time.tm_hour = static_cast<int>(*hour);
    time.tm_min = static_cast<int>(*minute);
    time.tm_sec = static_cast<int>(*second);
    return static_cast<std::int64_t>(timegm(&time));
}

}

std::optional<Entry> parseMlsd(std::string_view line)
{
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n'))
        line.remove_suffix(1);
    // Los datos no llevan espacios: el primero separa el nombre, que sí puede llevarlos.
    const std::size_t space = line.find(' ');
    if (space == std::string_view::npos)
        return std::nullopt;
    Entry entry;
    entry.name = std::string(line.substr(space + 1));
    if (!validName(entry.name))
        return std::nullopt;
    std::string_view facts = line.substr(0, space);
    bool typed = false;
    while (!facts.empty()) {
        const std::size_t end = facts.find(';');
        const std::string_view fact = facts.substr(0, end);
        facts.remove_prefix(end == std::string_view::npos ? facts.size() : end + 1);
        const std::size_t equals = fact.find('=');
        if (equals == std::string_view::npos)
            continue;
        const std::string key = lower(fact.substr(0, equals));
        const std::string_view value = fact.substr(equals + 1);
        if (key == "type") {
            const std::string type = lower(value);
            typed = true;
            if (type == "cdir" || type == "pdir")
                return std::nullopt;
            if (type == "file")
                entry.type = Entry::Type::File;
            else if (type == "dir")
                entry.type = Entry::Type::Directory;
            else if (type.find("link") != std::string::npos)
                entry.type = Entry::Type::Link;
            else
                entry.type = Entry::Type::Other;
        } else if (key == "size") {
            entry.size = number(value).value_or(0);
        } else if (key == "modify") {
            entry.modified = timestamp(value);
        } else if (key == "unix.mode") {
            // pyftpdlib los escribe como «0o600».
            if (const auto mode = number(value.substr(0, 2) == "0o" ? value.substr(2) : value, 8))
                entry.mode = static_cast<std::uint32_t>(*mode & 07777);
        }
    }
    if (!typed)
        return std::nullopt;
    return entry;
}

std::optional<Entry> parseList(std::string_view line)
{
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n'))
        line.remove_suffix(1);
    if (line.size() < 10)
        return std::nullopt;
    Entry entry;
    switch (line[0]) {
    case '-': entry.type = Entry::Type::File; break;
    case 'd': entry.type = Entry::Type::Directory; break;
    case 'l': entry.type = Entry::Type::Link; break;
    case 'b': case 'c': case 'p': case 's': entry.type = Entry::Type::Other; break;
    default: return std::nullopt;
    }
    std::uint32_t mode = 0;
    for (int i = 1; i <= 9; ++i) {
        const char c = line[static_cast<std::size_t>(i)];
        mode <<= 1;
        if (c != '-' && c != 'S' && c != 'T')
            mode |= 1;
    }
    entry.mode = mode;
    // Permisos, enlaces, dueño, grupo, tamaño, mes, día, hora o año; el resto es el nombre.
    std::size_t at = 0;
    std::string_view size;
    for (int field = 0; field < 8; ++field) {
        const std::size_t end = line.find(' ', at);
        if (end == std::string_view::npos)
            return std::nullopt;
        if (field == 4)
            size = line.substr(at, end - at);
        // Tras la última columna hay un solo espacio: los demás son del nombre.
        at = field == 7 ? end + 1 : line.find_first_not_of(' ', end);
        if (at == std::string_view::npos)
            return std::nullopt;
    }
    const auto bytes = number(size);
    if (!bytes)
        return std::nullopt;
    entry.size = *bytes;
    std::string_view name = line.substr(at);
    if (entry.type == Entry::Type::Link)
        name = name.substr(0, name.find(" -> "));
    entry.name = std::string(name);
    if (!validName(entry.name))
        return std::nullopt;
    return entry;
}

std::unique_ptr<Session> makeSession(Server server)
{
    if (server.port == 0)
        server.port = defaultPort(server.protocol);
    return server.protocol == Protocol::Sftp ? makeSftpSession(std::move(server))
                                             : makeFtpSession(std::move(server));
}

struct Worker::State {
    struct Pending {
        Job job;
        std::shared_ptr<CancelFlag> cancel;
    };

    std::unique_ptr<Session> session;
    Dispatch dispatch;
    std::mutex mutex;
    std::condition_variable wake;
    std::deque<Pending> queue;
    std::shared_ptr<CancelFlag> running;
    std::atomic<bool> closed = false;

    void cancelAll()
    {
        if (running)
            *running = true;
        for (const Pending &pending : queue)
            *pending.cancel = true;
    }
};

Worker::Worker(std::unique_ptr<Session> session, Dispatch dispatch)
    : m_state(std::make_shared<State>())
{
    m_state->session = std::move(session);
    m_state->dispatch = std::move(dispatch);
    std::thread([state = m_state] {
        for (;;) {
            State::Pending next;
            {
                std::unique_lock lock(state->mutex);
                state->running.reset();
                state->wake.wait(lock, [&] { return state->closed || !state->queue.empty(); });
                if (state->closed)
                    break;
                next = std::move(state->queue.front());
                state->queue.pop_front();
                state->running = next.cancel;
            }
            std::function<void()> publish = next.job(*state->session, *next.cancel);
            const std::lock_guard lock(state->mutex);
            if (publish && !state->closed) {
                state->dispatch([state, publish = std::move(publish)] {
                    // La sesión pudo cerrarse mientras el resultado esperaba su turno.
                    if (!state->closed)
                        publish();
                });
            }
        }
        state->session->disconnect();
    }).detach();
}

Worker::~Worker()
{
    const std::lock_guard lock(m_state->mutex);
    m_state->closed = true;
    m_state->cancelAll();
    m_state->wake.notify_all();
}

void Worker::post(Job job)
{
    const std::lock_guard lock(m_state->mutex);
    m_state->queue.push_back({std::move(job), std::make_shared<CancelFlag>(false)});
    m_state->wake.notify_all();
}

void Worker::cancel()
{
    const std::lock_guard lock(m_state->mutex);
    m_state->cancelAll();
}

}
