#define FUSE_USE_VERSION 31

#include "DragOut.h"

#include "editor/RemoteFile.hpp"

#include <fuse3/fuse.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <map>
#include <mutex>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace remote = editor::remote;
namespace fs = std::filesystem;

extern char **environ;

namespace {

constexpr const char *kPrefix = "code-editor-drag-";
/// Como en las demás transferencias: lo corto no llega a enseñar nada.
constexpr std::chrono::milliseconds kDelay{300};
/// Entre un archivo de una carpeta y el siguiente, quien copia deja un hueco.
constexpr std::chrono::seconds kGap{1};
using Clock = std::chrono::steady_clock;

/// Una conexión por arrastre; la biblioteca no admite dos órdenes a la vez.
struct Source {
    std::unique_ptr<remote::Session> session;
    std::mutex mutex;
    remote::CancelFlag cancel = false;
    editor::WindowId window = 0;
    // Lo que sigue lo protege el cerrojo del montaje.
    std::string name;
    std::uint64_t done = 0, total = 0;
    int opening = 0;
    Clock::time_point started, idleSince;
};

struct Node {
    std::shared_ptr<Source> source;
    std::string remote;
    remote::Entry entry;
    bool listed = false;
    std::map<std::string, std::shared_ptr<Node>> children;
    /// La descarga, mientras alguien la tenga abierta.
    std::mutex fetching;
    std::string cache;
    int opens = 0;
    /// Descargado entero alguna vez; lo protege el cerrojo del montaje.
    bool fetched = false;

    bool folder() const { return entry.type == remote::Entry::Type::Directory; }
};

fs::path runtimeFolder()
{
    const char *runtime = std::getenv("XDG_RUNTIME_DIR");
    std::error_code ignored;
    return runtime && *runtime ? fs::path(runtime) : fs::temp_directory_path(ignored);
}

void unmountStale(const std::string &folder)
{
    const char *arguments[] = {"fusermount3", "-u", "-z", "-q", folder.c_str(), nullptr};
    pid_t child = 0;
    if (posix_spawnp(&child, arguments[0], nullptr, nullptr, const_cast<char **>(arguments), environ) == 0)
        waitpid(child, nullptr, 0);
}

}

struct DragOut::Mount {
    fs::path folder, cache;
    struct fuse *fuse = nullptr;
    std::thread thread;
    mutable std::mutex mutex;
    std::shared_ptr<Node> root = std::make_shared<Node>();
    std::uint64_t serial = 0, copies = 0;
    std::atomic<int> open = 0;
    mode_t mask = 022;
    std::function<void()> notify;
    struct Drag {
        std::shared_ptr<Source> source;
        std::shared_ptr<Node> top;
    };
    std::vector<Drag> drags;

    static void count(const Node &node, std::size_t &files, std::size_t &fetched)
    {
        if (!node.folder()) {
            ++files;
            fetched += node.fetched;
        }
        for (const auto &[name, child] : node.children)
            count(*child, files, fetched);
    }

    /// El primer arrastre de esa ventana (0: de cualquiera) que sigue copiando. Con el cerrojo tomado.
    const Drag *running(editor::WindowId window, std::size_t &files, std::size_t &fetched) const
    {
        for (const Drag &drag : drags) {
            if ((window == 0 || drag.source->window == window) && running(drag, files, fetched))
                return &drag;
        }
        return nullptr;
    }

    static void missing(const Node &node, std::vector<std::string> &paths)
    {
        if (!node.folder() && !node.fetched)
            paths.push_back(node.remote);
        for (const auto &[name, child] : node.children)
            missing(*child, paths);
    }

    static bool running(const Drag &drag, std::size_t &files, std::size_t &fetched)
    {
        const Source &source = *drag.source;
        files = fetched = 0;
        count(*drag.top, files, fetched);
        return source.opening > 0 || (!source.cancel && fetched < files && Clock::now() - source.idleSince < kGap);
    }

    void closed(Source &source)
    {
        const std::lock_guard lock(mutex);
        if (--source.opening == 0)
            source.idleSince = Clock::now();
    }

    static Mount &self() { return *static_cast<Mount *>(fuse_get_context()->private_data); }

    /// Lee la carpeta la primera vez que alguien la mira.
    int list(Node &node)
    {
        {
            const std::lock_guard lock(mutex);
            if (node.listed)
                return 0;
        }
        std::vector<remote::Entry> entries;
        {
            const std::lock_guard lock(node.source->mutex);
            if (!node.source->session->list(node.remote, entries, node.source->cancel))
                return -EIO;
        }
        const std::lock_guard lock(mutex);
        if (node.listed)
            return 0;
        for (const remote::Entry &entry : entries) {
            // No se siguen enlaces simbólicos, como al descargar carpetas.
            if (entry.type != remote::Entry::Type::File && entry.type != remote::Entry::Type::Directory)
                continue;
            auto child = std::make_shared<Node>();
            child->source = node.source;
            child->remote = remote::joinPath(node.remote, entry.name);
            child->entry = entry;
            node.children.emplace(entry.name, std::move(child));
        }
        node.listed = true;
        return 0;
    }

    int find(const char *path, std::shared_ptr<Node> &node)
    {
        node = root;
        const std::string_view whole(path);
        for (std::size_t start = 1; start < whole.size();) {
            std::size_t end = whole.find('/', start);
            if (end == std::string_view::npos)
                end = whole.size();
            if (!node->folder() && node != root)
                return -ENOTDIR;
            if (node != root) {
                if (const int failed = list(*node))
                    return failed;
            }
            const std::lock_guard lock(mutex);
            const auto found = node->children.find(std::string(whole.substr(start, end - start)));
            if (found == node->children.end())
                return -ENOENT;
            node = found->second;
            start = end + 1;
        }
        return 0;
    }

    static int getattr(const char *path, struct stat *out, fuse_file_info *)
    {
        Mount &mount = self();
        std::shared_ptr<Node> node;
        if (const int failed = mount.find(path, node))
            return failed;
        std::memset(out, 0, sizeof *out);
        out->st_uid = getuid();
        out->st_gid = getgid();
        const bool folder = node == mount.root || node->folder();
        // Quien copia conserva estos permisos, así que son los de algo recién creado; escribir aquí lo impide «ro».
        out->st_mode = folder ? S_IFDIR | (0777 & ~mount.mask) : S_IFREG | (0666 & ~mount.mask);
        out->st_nlink = folder ? 2 : 1;
        out->st_size = folder ? 0 : static_cast<off_t>(node->entry.size);
        out->st_mtime = static_cast<time_t>(node->entry.modified.value_or(0));
        return 0;
    }

    static int readdir(const char *path, void *buffer, fuse_fill_dir_t fill, off_t, fuse_file_info *,
                       fuse_readdir_flags)
    {
        Mount &mount = self();
        std::shared_ptr<Node> node;
        if (const int failed = mount.find(path, node))
            return failed;
        if (node != mount.root) {
            if (const int failed = mount.list(*node))
                return failed;
        }
        fill(buffer, ".", nullptr, 0, static_cast<fuse_fill_dir_flags>(0));
        fill(buffer, "..", nullptr, 0, static_cast<fuse_fill_dir_flags>(0));
        const std::lock_guard lock(mount.mutex);
        for (const auto &[name, child] : node->children)
            fill(buffer, name.c_str(), nullptr, 0, static_cast<fuse_fill_dir_flags>(0));
        return 0;
    }

    static int openFile(const char *path, fuse_file_info *info)
    {
        Mount &mount = self();
        std::shared_ptr<Node> node;
        if (const int failed = mount.find(path, node))
            return failed;
        if ((info->flags & O_ACCMODE) != O_RDONLY)
            return -EROFS;
        const std::lock_guard fetching(node->fetching);
        Source &source = *node->source;
        ++mount.open;
        {
            const std::lock_guard lock(mount.mutex);
            if (source.opening++ == 0 && Clock::now() - source.idleSince >= kGap)
                source.started = Clock::now();
            source.name = node->entry.name;
            source.done = 0;
            source.total = node->entry.size;
        }
        if (mount.notify)
            mount.notify();
        if (node->opens == 0) {
            std::string local;
            {
                const std::lock_guard lock(mount.mutex);
                local = (mount.cache / std::to_string(++mount.copies)).string();
            }
            remote::FileStamp stamp;
            remote::Status status;
            {
                const std::lock_guard lock(node->source->mutex);
                status = remote::download(*node->source->session, node->remote, local, stamp, source.cancel,
                                          [&](std::uint64_t done, std::uint64_t) {
                    const std::lock_guard progress(mount.mutex);
                    source.done = done;
                });
            }
            std::error_code ignored;
            // Con otro tamaño que el anunciado, quien copia recibiría un archivo recortado sin saberlo.
            if (!status || fs::file_size(local, ignored) != node->entry.size) {
                fs::remove(local, ignored);
                mount.closed(source);
                --mount.open;
                return -EIO;
            }
            node->cache = std::move(local);
        }
        const int file = ::open(node->cache.c_str(), O_RDONLY);
        if (file < 0) {
            mount.closed(source);
            --mount.open;
            return -EIO;
        }
        ++node->opens;
        {
            const std::lock_guard lock(mount.mutex);
            node->fetched = true;
            source.done = node->entry.size;
        }
        info->fh = static_cast<std::uint64_t>(file);
        return 0;
    }

    static int read(const char *, char *buffer, std::size_t size, off_t offset, fuse_file_info *info)
    {
        const ssize_t got = pread(static_cast<int>(info->fh), buffer, size, offset);
        return got < 0 ? -errno : static_cast<int>(got);
    }

    static int release(const char *path, fuse_file_info *info)
    {
        Mount &mount = self();
        ::close(static_cast<int>(info->fh));
        std::shared_ptr<Node> node;
        if (mount.find(path, node) == 0) {
            const std::lock_guard fetching(node->fetching);
            if (--node->opens == 0) {
                std::error_code ignored;
                fs::remove(node->cache, ignored);
            }
            mount.closed(*node->source);
        }
        --mount.open;
        return 0;
    }

    bool start()
    {
        // La máscara solo se lee cambiándola: se hace una vez, antes de que haya hilos del montaje.
        mask = ::umask(0);
        ::umask(mask);
        const std::string name = kPrefix + std::to_string(getpid());
        static std::atomic<int> mounts = 0;
        folder = runtimeFolder() / (name + "-" + std::to_string(++mounts));
        cache = folder.string() + ".cache";
        std::error_code failed;
        // Privadas: pueden llevar contraseñas de un config.php.
        for (const fs::path &made : {folder, cache}) {
            fs::create_directory(made, failed);
            fs::permissions(made, fs::perms::owner_all, failed);
            if (failed)
                return false;
        }
        static fuse_operations operations = [] {
            fuse_operations table{};
            table.getattr = getattr;
            table.readdir = readdir;
            table.open = openFile;
            table.read = read;
            table.release = release;
            return table;
        }();
        const char *arguments[] = {"code-editor", "-o", "ro", nullptr};
        fuse_args args = FUSE_ARGS_INIT(3, const_cast<char **>(arguments));
        fuse = fuse_new(&args, &operations, sizeof operations, this);
        fuse_opt_free_args(&args);
        if (!fuse || fuse_mount(fuse, folder.c_str()) != 0)
            return false;
        thread = std::thread([handle = fuse] {
            fuse_loop_mt(handle, 0);
        });
        return true;
    }

    ~Mount()
    {
        {
            const std::lock_guard lock(mutex);
            for (const Drag &drag : drags)
                drag.source->cancel = true;
        }
        if (thread.joinable()) {
            // Desmontar desde fuera despierta al bucle; «-z» no espera a quien siga mirando.
            unmountStale(folder.string());
            thread.join();
        }
        if (fuse)
            fuse_destroy(fuse);
        std::error_code ignored;
        fs::remove(folder, ignored);
        fs::remove_all(cache, ignored);
    }
};

DragOut::DragOut()
{
    std::error_code ignored;
    std::vector<fs::path> stale;
    for (const fs::directory_entry &item : fs::directory_iterator(runtimeFolder(), ignored)) {
        const std::string name = item.path().filename().string();
        if (name.rfind(kPrefix, 0) != 0)
            continue;
        const long owner = std::strtol(name.c_str() + std::strlen(kPrefix), nullptr, 10);
        if (owner > 0 && kill(static_cast<pid_t>(owner), 0) != 0 && errno == ESRCH)
            stale.push_back(item.path());
    }
    for (const fs::path &path : stale) {
        if (path.extension() != ".cache")
            unmountStale(path.string());
        fs::remove_all(path, ignored);
    }
}

DragOut::~DragOut() = default;

std::optional<std::string> DragOut::add(std::unique_ptr<remote::Session> session, const std::string &path,
                                        const remote::Entry &entry, editor::WindowId window)
{
    if (!m_mount && !m_unavailable) {
        auto mount = std::make_unique<Mount>();
        mount->notify = onActivity;
        if (mount->start())
            m_mount = std::move(mount);
        else
            m_unavailable = true;
    }
    if (!m_mount || !remote::validName(entry.name))
        return std::nullopt;
    auto source = std::make_shared<Source>();
    source->session = std::move(session);
    source->window = window;
    auto item = std::make_shared<Node>();
    item->source = source;
    item->remote = path;
    item->entry = entry;
    // Cada arrastre en su carpeta: dos archivos con el mismo nombre no se pisan.
    auto folder = std::make_shared<Node>();
    folder->entry.type = remote::Entry::Type::Directory;
    folder->listed = true;
    folder->children.emplace(entry.name, item);
    const std::lock_guard lock(m_mount->mutex);
    m_mount->drags.push_back({std::move(source), std::move(item)});
    const std::string number = std::to_string(++m_mount->serial);
    m_mount->root->children.emplace(number, std::move(folder));
    return (m_mount->folder / number / entry.name).string();
}

std::optional<DragOut::Progress> DragOut::progress(editor::WindowId window) const
{
    if (!m_mount)
        return std::nullopt;
    const std::lock_guard lock(m_mount->mutex);
    std::size_t files = 0, fetched = 0;
    const Mount::Drag *drag = m_mount->running(window, files, fetched);
    if (!drag || (!drag->source->cancel && Clock::now() - drag->source->started < kDelay))
        return std::nullopt;
    const Source &source = *drag->source;
    // Con el archivo ya entregado y sin cerrar, el número es el suyo y no el siguiente.
    const bool delivered = source.done >= source.total && fetched > 0;
    return Progress{source.name, std::min(fetched + (delivered ? 0 : 1), files), files, source.done, source.total,
                    source.cancel};
}

std::vector<std::string> DragOut::cancel(editor::WindowId window)
{
    std::vector<std::string> missing;
    if (!m_mount)
        return missing;
    const std::lock_guard lock(m_mount->mutex);
    std::size_t files = 0, fetched = 0;
    for (const Mount::Drag &drag : m_mount->drags) {
        if (drag.source->window != window || !Mount::running(drag, files, fetched))
            continue;
        drag.source->cancel = true;
        if (drag.top->folder())
            Mount::missing(*drag.top, missing);
    }
    return missing;
}

bool DragOut::copying(editor::WindowId window) const
{
    if (!m_mount)
        return false;
    const std::lock_guard lock(m_mount->mutex);
    std::size_t files = 0, fetched = 0;
    return m_mount->running(window, files, fetched) != nullptr;
}

bool DragOut::active() const
{
    // Con 0, cualquier ventana.
    return copying(0);
}

bool DragOut::contains(const std::string &local) const
{
    return m_mount && local.rfind(m_mount->folder.string() + "/", 0) == 0;
}

bool DragOut::busy() const
{
    return m_mount && m_mount->open > 0;
}
