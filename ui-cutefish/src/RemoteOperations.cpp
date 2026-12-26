#include "RemoteOperations.h"

#include "FileActions.h"
#include "MainWindow.h"
#include "ServerPalette.h"
#include "base/i18n.h"
#include "ui/clipboard.h"

#include <utility>

namespace i18n = cutefish::i18n;
namespace remote = editor::remote;
using i18n::tr;
using Kind = remote::Operation::Kind;

void RemoteOperations::perform(RemoteAction action, const std::string &path, MainWindow &window)
{
    if (!window.isConnected())
        return;
    const std::string name = remote::fileName(path);
    switch (action) {
    case RemoteAction::CopyPath:
        cutefish::ui::Clipboard::setText(path);
        break;
    case RemoteAction::NewFile:
    case RemoteAction::NewFolder:
        ask(action, path, {}, window.id());
        break;
    case RemoteAction::Rename:
    case RemoteAction::Delete:
        if (m_files.edits().uses(path, window.remoteProfile())) {
            window.report(tr("Close it first"),
                          i18n::format(tr("“{name}” is open. Close its tabs before renaming or deleting it."),
                                       {{"name", name}}));
        } else if (action == RemoteAction::Rename) {
            ask(action, path, name, window.id());
        } else {
            confirmDelete(path, window);
        }
        break;
    case RemoteAction::Duplicate: {
        for (const editor::DocumentId id : m_files.edits().documents(window.remoteProfile())) {
            if (m_files.edits().path(id) != path || !m_files.isDirty(id))
                continue;
            window.report(tr("The server copy will be duplicated"),
                          i18n::format(tr("“{name}” has unsaved changes, which the copy will not include."),
                                       {{"name", name}}));
            const editor::WindowId owner = window.id();
            window.whenNoDialog([this, path, name, owner] { ask(RemoteAction::Duplicate, path, name, owner); });
            return;
        }
        ask(action, path, name, window.id());
        break;
    }
    }
}

void RemoteOperations::ask(RemoteAction action, const std::string &path, const std::string &value,
                           editor::WindowId window, const std::string &error)
{
    MainWindow *host = m_files.window(window);
    if (!host || !host->isConnected())
        return;
    const std::string name = remote::fileName(path);
    std::string title, accept;
    switch (action) {
    case RemoteAction::NewFile:
        title = tr("New File"), accept = tr("Create");
        break;
    case RemoteAction::NewFolder:
        title = tr("New Folder"), accept = tr("Create");
        break;
    case RemoteAction::Rename:
        title = i18n::format(tr("Rename “{name}”"), {{"name", name}}), accept = tr("Rename");
        break;
    default:
        title = i18n::format(tr("Duplicate “{name}”"), {{"name", name}}), accept = tr("Duplicate");
    }
    host->askRemoteName(title, value, remote::stemLength(value), accept, error,
                        [this, action, path, window](const std::string &typed) { named(action, path, typed, window); });
}

void RemoteOperations::named(RemoteAction action, const std::string &path, const std::string &name,
                             editor::WindowId window)
{
    const bool creating = action == RemoteAction::NewFile || action == RemoteAction::NewFolder;
    const std::string folder = creating ? path : remote::parentPath(path);
    const std::string target = remote::joinPath(folder, name);
    // Aceptar el nombre sin cambiarlo no hace nada al renombrar.
    if (action == RemoteAction::Rename && target == path)
        return;
    const Kind kind = action == RemoteAction::NewFile     ? Kind::NewFile
        : action == RemoteAction::NewFolder               ? Kind::NewFolder
        : action == RemoteAction::Rename                  ? Kind::Rename
                                                          : Kind::Duplicate;
    run(kind, action, creating ? target : path, target, folder, window);
}

void RemoteOperations::confirmDelete(const std::string &path, MainWindow &window)
{
    const editor::WindowId owner = window.id();
    // El último botón es el principal y no elimina.
    window.ask(i18n::format(tr("Delete “{name}”?"), {{"name", remote::fileName(path)}}),
               window.remoteName() + "\n" + path + "\n\n" + tr("This cannot be undone."),
               {tr("Delete"), tr("Cancel")}, [this, path, owner](int choice) {
                   if (choice == 0)
                       run(Kind::Delete, RemoteAction::Delete, path, {}, remote::parentPath(path), owner);
               });
}

void RemoteOperations::run(Kind kind, RemoteAction action, const std::string &path, const std::string &target,
                           const std::string &folder, editor::WindowId window)
{
    MainWindow *host = m_files.window(window);
    if (!host || !host->remoteTree())
        return;
    const std::shared_ptr<remote::Tree> tree = host->remoteTree();
    auto operation = std::make_shared<remote::Operation>(tree->browser(), kind, path, target);
    const auto job = m_jobs.emplace(m_jobs.end());
    *job = cutefish::base::runInThread(
        [operation] { return operation->run(); },
        [this, job, action, path, target, folder, window, tree = std::weak_ptr(tree)](remote::Status status) {
            // Se llega desde la función que entrega el trabajo: destruirlo no debe cortarla.
            job->detach();
            m_jobs.erase(job);
            MainWindow *host = m_files.window(window);
            // Desconectado mientras tanto: ya no hay árbol que actualizar.
            if (!host || !tree.lock() || host->remoteTree() != tree.lock())
                return;
            host->refreshRemoteFolder(folder);
            const bool named = action != RemoteAction::Delete;
            const std::string subject = action == RemoteAction::NewFile || action == RemoteAction::NewFolder ? folder : path;
            if (named && status.error == remote::Error::Exists) {
                const bool creating = action == RemoteAction::NewFile || action == RemoteAction::NewFolder;
                ask(action, creating ? folder : path, remote::fileName(target), window,
                    tr("That name is already in use"));
                return;
            }
            if (status) {
                if (named)
                    host->selectRemote(target);
                return;
            }
            const std::string cause = status.error == remote::Error::NotFound ? std::string(tr("The file does not exist"))
                : status.error == remote::Error::Denied                       ? std::string(tr("No permission"))
                                        : remoteCause(status.error, status.detail, true);
            host->report(tr("Could not complete the operation"), subject + "\n\n" + cause);
        });
}
