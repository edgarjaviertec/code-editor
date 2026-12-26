#include "RemoteEdits.h"

#include "FileActions.h"
#include "MainWindow.h"
#include "ProjectSidebar.h"
#include "base/i18n.h"

#include <algorithm>
#include <cstdlib>
#include <limits>
#include <utility>

namespace i18n = cutefish::i18n;
namespace remote = editor::remote;
namespace fs = std::filesystem;
using i18n::tr;

namespace {

std::string name(const std::string &path)
{
    return remote::fileName(path);
}

std::string cause(const remote::Status &status)
{
    if (status.error == remote::Error::NotFound)
        return tr("The file does not exist");
    if (status.error == remote::Error::Denied)
        return tr("No permission");
    return remoteCause(status.error, status.detail, true);
}

}

RemoteEdits::RemoteEdits(FileActions &files)
    : m_files(files)
{
    // Carpeta propia y nueva: nadie más puede haber dejado nada en ella.
    std::string pattern = (fs::temp_directory_path() / "code-editor-remote-XXXXXX").string();
    if (::mkdtemp(pattern.data()))
        m_folder = pattern;
}

RemoteEdits::~RemoteEdits()
{
    std::error_code ignored;
    if (!m_folder.empty())
        fs::remove_all(m_folder, ignored);
}

std::string RemoteEdits::server(editor::DocumentId id) const
{
    const auto found = m_edits.find(id);
    return found == m_edits.end() ? std::string() : found->second.server;
}

std::string RemoteEdits::profile(editor::DocumentId id) const
{
    const auto found = m_edits.find(id);
    return found == m_edits.end() ? std::string() : found->second.profile;
}

std::string RemoteEdits::local(editor::DocumentId id) const
{
    const auto found = m_edits.find(id);
    return found == m_edits.end() ? std::string() : found->second.file->local();
}

std::string RemoteEdits::path(editor::DocumentId id) const
{
    const auto found = m_edits.find(id);
    return found == m_edits.end() ? std::string() : found->second.file->path();
}

bool RemoteEdits::isUnsent(editor::DocumentId id) const
{
    const auto found = m_edits.find(id);
    return found != m_edits.end() && (found->second.unsent || found->second.uploading);
}

bool RemoteEdits::isUploading() const
{
    for (const auto &[id, edit] : m_edits) {
        if (edit.uploading)
            return true;
    }
    return false;
}

bool RemoteEdits::isUploading(editor::DocumentId id) const
{
    const auto found = m_edits.find(id);
    return found != m_edits.end() && found->second.uploading;
}

std::optional<editor::DocumentId> RemoteEdits::uploadingDocument() const
{
    for (const auto &[id, edit] : m_edits) {
        if (edit.uploading)
            return id;
    }
    return std::nullopt;
}

void RemoteEdits::whenUploaded(editor::DocumentId id, std::function<void(bool)> done)
{
    if (!isUploading(id))
        return done(!isUnsent(id));
    m_edits.at(id).waiting.push_back(std::move(done));
}

UploadState RemoteEdits::state(editor::DocumentId id, bool modified) const
{
    const auto found = m_edits.find(id);
    if (found == m_edits.end())
        return UploadState::Local;
    if (found->second.uploading)
        return UploadState::Uploading;
    return found->second.unsent || modified ? UploadState::Pending : UploadState::Clean;
}

std::vector<editor::DocumentId> RemoteEdits::documents(const std::string &profile) const
{
    std::vector<editor::DocumentId> ids;
    for (const auto &[id, edit] : m_edits) {
        if (edit.profile == profile)
            ids.push_back(id);
    }
    return ids;
}

void RemoteEdits::open(const std::string &path, MainWindow &window)
{
    const std::string profile = window.remoteProfile();
    const std::shared_ptr<remote::Tree> tree = window.remoteTree();
    if (!tree || m_folder.empty())
        return;
    for (const auto &[id, edit] : m_edits) {
        if (edit.profile == profile && edit.file->path() == path) {
            if (MainWindow *owner = m_files.windowOf(id)) {
                owner->selectDocument(id);
                owner->activate();
            }
            return;
        }
    }
    const std::string key = profile + "\n" + path;
    if (m_fetching.count(key))
        return;
    const fs::path parent = m_folder / std::to_string(++m_copies);
    std::error_code failed;
    fs::create_directory(parent, failed);
    const std::string title = i18n::format(tr("Could not open “{name}”"), {{"name", name(path)}});
    if (failed) {
        window.report(title, failed.message());
        return;
    }
    auto file = std::make_shared<remote::OpenFile>(tree->browser(), path, (parent / name(path)).string());
    const std::string server = window.remoteName();
    const editor::WindowId host = window.id();
    Fetch &fetch = m_fetching[key];
    fetch = {host, name(path), m_copies, {}};
    window.updateDocuments();
    fetch.job = cutefish::base::runInThread(
        [file] { return file->fetch(); },
        [this, file, path, key, profile, server, host, title](remote::Status status) {
            m_fetching.erase(std::string(key));
            MainWindow *target = m_files.window(host);
            if (!target)
                return;
            target->updateDocuments();
            if (!status) {
                target->report(title, path + "\n\n" + cause(status));
                return;
            }
            m_files.open({file->local()}, *target, [this, file, profile, server](editor::DocumentId id) {
                Edit &edit = m_edits[id];
                edit.profile = profile;
                edit.server = server;
                edit.file = file;
                refresh(id);
            });
        });
}

std::vector<OpenDocument> RemoteEdits::loading(editor::WindowId window) const
{
    std::vector<const Fetch *> pending;
    for (const auto &[key, fetch] : m_fetching) {
        if (fetch.window == window)
            pending.push_back(&fetch);
    }
    std::sort(pending.begin(), pending.end(), [](const Fetch *a, const Fetch *b) { return a->number < b->number; });
    std::vector<OpenDocument> documents;
    for (const Fetch *fetch : pending) {
        OpenDocument document;
        // No son documentos: su número se cuenta desde arriba para no coincidir con ninguno.
        document.id = std::numeric_limits<editor::DocumentId>::max() - fetch->number;
        document.title = fetch->name;
        document.loading = true;
        documents.push_back(std::move(document));
    }
    return documents;
}

void RemoteEdits::forget(editor::DocumentId id)
{
    const auto found = m_edits.find(id);
    if (found == m_edits.end())
        return;
    Edit edit = std::move(found->second);
    m_edits.erase(found);
    // Con una subida en marcha, la instantánea aún se está leyendo: se borra al salir.
    std::error_code ignored;
    if (!edit.uploading)
        fs::remove_all(fs::path(edit.file->local()).parent_path(), ignored);
    else
        edit.job.detach();
    for (const auto &done : edit.waiting)
        done(false);
    notifyIdle();
}

void RemoteEdits::upload(editor::DocumentId id, std::function<void(bool)> done)
{
    const auto found = m_edits.find(id);
    if (found == m_edits.end()) {
        if (done)
            done(false);
        return;
    }
    Edit &edit = found->second;
    // Un guardado nuevo vuelve a intentarlo, y si sigue sin red vuelve a avisar.
    if (std::none_of(m_edits.begin(), m_edits.end(), [&edit](const auto &other) {
            return other.second.profile == edit.profile && other.second.uploading;
        }))
        m_lost.erase(edit.profile);
    edit.unsent = true;
    if (done)
        edit.waiting.push_back(std::move(done));
    // La subida en marcha, al terminar, vuelve a empezar con lo último.
    if (edit.uploading)
        edit.outdated = true;
    else
        start(id, false);
    refresh(id);
}

void RemoteEdits::start(editor::DocumentId id, bool overwrite)
{
    const auto found = m_edits.find(id);
    if (found == m_edits.end())
        return;
    Edit &edit = found->second;
    std::shared_ptr<remote::Tree> tree;
    for (MainWindow *window : m_files.windows()) {
        if (window->remoteProfile() == edit.profile)
            tree = window->remoteTree();
    }
    if (!tree) {
        failed(id, i18n::format(tr("Not connected to {name}"), {{"name", edit.server}}));
        return;
    }
    edit.file->attach(tree->browser());
    if (const remote::Status status = edit.file->snapshot(); !status) {
        failed(id, cause(status));
        return;
    }
    edit.uploading = true;
    edit.outdated = false;
    struct Result {
        remote::Status status;
        remote::FileState state = remote::FileState::Unchanged;
    };
    edit.job = cutefish::base::runInThread(
        [file = edit.file, overwrite] {
            Result result;
            result.status = file->publish(overwrite, result.state);
            return result;
        },
        [this, id](Result result) { finished(id, result.status, result.state); });
    refresh(id);
}

void RemoteEdits::finished(editor::DocumentId id, const remote::Status &status, remote::FileState state)
{
    const auto found = m_edits.find(id);
    if (found == m_edits.end())
        return;
    Edit &edit = found->second;
    edit.uploading = false;
    refresh(id);
    if (status)
        m_lost.erase(edit.profile);
    if (!status) {
        failed(id, cause(status), status.error == remote::Error::Network);
    } else if (state != remote::FileState::Unchanged) {
        conflict(id, state);
    } else if (edit.outdated) {
        start(id, false);
    } else {
        edit.unsent = false;
        refresh(id);
        resolve(id, true);
    }
    notifyIdle();
}

void RemoteEdits::notifyIdle()
{
    // Se saca antes de llamarla: puede volver a pedir el aviso.
    if (!isUploading()) {
        if (const auto next = std::exchange(whenIdle, nullptr))
            next();
    }
}

void RemoteEdits::resolve(editor::DocumentId id, bool published)
{
    const auto found = m_edits.find(id);
    if (found == m_edits.end())
        return;
    // Lo que espera puede cerrar el documento y borrar su entrada.
    for (const auto &done : std::exchange(found->second.waiting, {}))
        done(published);
}

void RemoteEdits::failed(editor::DocumentId id, const std::string &reason, bool network)
{
    whenIdle = nullptr;
    if (MainWindow *busy = m_files.windowOf(id); busy && busy->hasDialog()) {
        busy->whenNoDialog([this, id, reason, network] { failed(id, reason, network); });
        return;
    }
    MainWindow *host = m_files.windowOf(id);
    const auto found = m_edits.find(id);
    if (!host || found == m_edits.end())
        return resolve(id, false);
    const std::string path = found->second.file->path();
    // Sigue pendiente, con su nube.
    if (network && !m_lost.insert(found->second.profile).second)
        return resolve(id, false);
    host->ask(network ? i18n::format(tr("Connection to {name} lost"), {{"name", found->second.server}})
                      : i18n::format(tr("Could not upload “{name}”"), {{"name", name(path)}}),
              path + "\n\n" + reason,
              {tr("Cancel"), tr("Save a Local Copy…"), network ? tr("Reconnect") : tr("Retry")}, [this, id](int choice) {
        if (choice == 2)
            start(id, false);
        else if (choice == 1)
            saveCopy(id);
        else
            resolve(id, false);
    });
}

void RemoteEdits::conflict(editor::DocumentId id, remote::FileState state)
{
    whenIdle = nullptr;
    if (MainWindow *busy = m_files.windowOf(id); busy && busy->hasDialog()) {
        busy->whenNoDialog([this, id, state] { conflict(id, state); });
        return;
    }
    MainWindow *host = m_files.windowOf(id);
    const auto found = m_edits.find(id);
    if (!host || found == m_edits.end())
        return resolve(id, false);
    const std::string path = found->second.file->path();
    std::string title, reason;
    switch (state) {
    case remote::FileState::Missing:
        title = i18n::format(tr("“{name}” is no longer on the server"), {{"name", name(path)}});
        reason = tr("It was deleted or moved after you opened it.");
        break;
    case remote::FileState::Link:
        title = i18n::format(tr("“{name}” is a symbolic link"), {{"name", name(path)}});
        reason = tr("Uploading would replace the link with a file.");
        break;
    case remote::FileState::Unverifiable:
        title = i18n::format(tr("Cannot check “{name}”"), {{"name", name(path)}});
        reason = tr("The server does not report dates, so a change made by someone else may go unnoticed.");
        break;
    default:
        title = i18n::format(tr("“{name}” changed on the server"), {{"name", name(path)}});
        reason = tr("Someone else modified it after you opened it.");
    }
    // Un enlace no se sustituye nunca. El último botón es el principal: la copia, que no pisa nada.
    std::vector<std::string> buttons{tr("Cancel")};
    if (state != remote::FileState::Link)
        buttons.push_back(tr("Overwrite"));
    buttons.push_back(tr("Save a Local Copy…"));
    const int copy = static_cast<int>(buttons.size()) - 1;
    host->ask(title, path + "\n\n" + reason, std::move(buttons), [this, id, copy](int choice) {
        if (choice == copy)
            saveCopy(id);
        else if (choice == 1)
            start(id, true);
        else
            resolve(id, false);
    });
}

/// La copia no publica nada: el archivo sigue pendiente.
void RemoteEdits::saveCopy(editor::DocumentId id)
{
    MainWindow *host = m_files.windowOf(id);
    const std::string source = local(id);
    if (!host || source.empty())
        return resolve(id, false);
    host->chooseSavePath(name(source), [this, id, source](const std::string &path) {
        if (!path.empty()) {
            std::error_code failed;
            fs::copy_file(source, path, fs::copy_options::overwrite_existing, failed);
            if (MainWindow *current = m_files.windowOf(id); current && failed)
                current->report(i18n::format(tr("Could not save “{name}”"), {{"name", name(path)}}), failed.message());
        }
        resolve(id, false);
    });
}

void RemoteEdits::refresh(editor::DocumentId id)
{
    if (MainWindow *host = m_files.windowOf(id))
        host->sync();
}

bool RemoteEdits::uses(const std::string &path, const std::string &profile) const
{
    const auto within = [&path](const std::string &other) {
        return other == path || other.compare(0, path.size() + 1, path + "/") == 0;
    };
    for (const editor::DocumentId id : documents(profile)) {
        if (within(this->path(id)))
            return true;
    }
    const std::string prefix = profile + "\n";
    return std::any_of(m_fetching.begin(), m_fetching.end(), [&](const auto &item) {
        return item.first.compare(0, prefix.size(), prefix) == 0 && within(item.first.substr(prefix.size()));
    });
}
