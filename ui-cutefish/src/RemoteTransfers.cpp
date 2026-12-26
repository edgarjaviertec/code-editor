#include "RemoteTransfers.h"

#include "FileActions.h"
#include "MainWindow.h"
#include "base/i18n.h"

#include <cstdio>
#include <ctime>
#include <filesystem>
#include <utility>

namespace i18n = cutefish::i18n;
namespace remote = editor::remote;
namespace fs = std::filesystem;
using i18n::tr;
using Direction = remote::Transfer::Direction;

namespace {

std::string describe(const remote::FileInfo &info)
{
    char size[32];
    if (info.size < 1000)
        std::snprintf(size, sizeof size, "%llu B", static_cast<unsigned long long>(info.size));
    else if (info.size < 1000 * 1000)
        std::snprintf(size, sizeof size, "%.0f kB", info.size / 1e3);
    else if (info.size < 1000 * 1000 * 1000)
        std::snprintf(size, sizeof size, "%.1f MB", info.size / 1e6);
    else
        std::snprintf(size, sizeof size, "%.2f GB", info.size / 1e9);
    if (!info.modified)
        return size;
    const std::time_t when = *info.modified;
    std::tm local{};
    char date[64] = "";
    if (localtime_r(&when, &local))
        std::strftime(date, sizeof date, "%x %H:%M", &local);
    return std::string(size) + ", " + date;
}

std::string cause(const remote::Status &status)
{
    if (status.error == remote::Error::NotFound)
        return tr("The file does not exist");
    if (status.error == remote::Error::Denied)
        return tr("No permission");
    if (status.error == remote::Error::Exists)
        return tr("A file with that name already exists");
    if (status.detail == "local")
        return tr("The local file could not be read or written");
    return remoteCause(status.error, status.detail, true);
}

fs::path resolved(const std::string &path)
{
    std::error_code ignored;
    return fs::weakly_canonical(path, ignored);
}

/// Los lotes cortos no llegan a enseñar nada.
constexpr std::chrono::milliseconds kDelay{300};

}

RemoteTransfers::RemoteTransfers(FileActions &files)
    : m_files(files)
{
    m_ticker.onTimeout = [this] {
        for (const auto &[window, batch] : m_batches)
            publish(window);
    };
}

std::optional<TransferProgress> RemoteTransfers::progress(editor::WindowId window) const
{
    const auto found = m_batches.find(window);
    if (found == m_batches.end())
        return {};
    const Batch &batch = *found->second;
    const remote::Transfer &transfer = *batch.transfer;
    if (transfer.finished() || (!transfer.cancelled() && std::chrono::steady_clock::now() - batch.started < kDelay))
        return {};
    const bool upload = transfer.direction() == Direction::Upload;
    return TransferProgress{upload, remote::fileName(upload ? transfer.item().local : transfer.item().remote),
                            transfer.shownIndex() + 1, transfer.shownCount(), transfer.done(), transfer.total(),
                            transfer.cancelled()};
}

void RemoteTransfers::publish(editor::WindowId window)
{
    if (MainWindow *host = m_files.window(window))
        host->setTransfer(progress(window));
}

void RemoteTransfers::whenFinished(editor::WindowId window, std::function<void(bool)> done)
{
    const auto found = m_batches.find(window);
    if (found == m_batches.end())
        return done(true);
    found->second->waiting.push_back(std::move(done));
}

void RemoteTransfers::cancel(editor::WindowId window)
{
    // La comprobación o la copia en marcha termina como cancelada y cierra el lote.
    if (Batch *batch = find(window)) {
        batch->transfer->cancel();
        publish(window);
    }
}

RemoteTransfers::Batch *RemoteTransfers::find(editor::WindowId window)
{
    const auto found = m_batches.find(window);
    return found == m_batches.end() ? nullptr : found->second.get();
}

bool RemoteTransfers::refuseIfBusy(MainWindow &window)
{
    if (!isBusy(window.id()))
        return false;
    window.report(tr("A transfer is already in progress"), tr("Wait for it to finish or cancel it."));
    return true;
}

void RemoteTransfers::upload(const std::string &folder, MainWindow &window)
{
    if (!window.isConnected() || refuseIfBusy(window))
        return;
    const editor::WindowId id = window.id();
    const std::string profile = window.remoteProfile();
    window.chooseForUpload(i18n::format(tr("Upload to {folder}"), {{"folder", folder}}),
                           [this, folder, id, profile](const std::vector<std::string> &paths) {
        send(paths, folder, id, profile);
    });
}

void RemoteTransfers::uploadFolder(const std::string &folder, MainWindow &window)
{
    if (!window.isConnected() || refuseIfBusy(window))
        return;
    const editor::WindowId id = window.id();
    const std::string profile = window.remoteProfile();
    window.chooseFolderForUpload(i18n::format(tr("Upload to {folder}"), {{"folder", folder}}),
                                 [this, folder, id, profile](const std::string &path) {
        send({path}, folder, id, profile);
    });
}

void RemoteTransfers::upload(const std::vector<std::string> &paths, const std::string &folder, MainWindow &window)
{
    if (!window.isConnected() || refuseIfBusy(window))
        return;
    send(paths, folder, window.id(), window.remoteProfile());
}

void RemoteTransfers::send(const std::vector<std::string> &paths, const std::string &folder, editor::WindowId window,
                           const std::string &profile)
{
    std::vector<remote::Transfer::Item> items;
    for (const std::string &path : paths)
        items.push_back({path, remote::joinPath(folder, fs::path(path).filename().string())});
    start(Direction::Upload, std::move(items), window, profile, folder);
}

void RemoteTransfers::download(const std::string &path, MainWindow &window)
{
    if (!window.isConnected() || refuseIfBusy(window))
        return;
    const editor::WindowId id = window.id();
    const std::string profile = window.remoteProfile();
    const std::string name = remote::fileName(path);
    window.chooseDownloadFolder(i18n::format(tr("Download “{name}” to"), {{"name", name}}),
                                [this, path, name, id, profile](const std::string &folder) {
        start(Direction::Download, {{(fs::path(folder) / name).string(), path}}, id, profile, folder);
    });
}

void RemoteTransfers::start(Direction direction, std::vector<remote::Transfer::Item> items, editor::WindowId window,
                            const std::string &profile, const std::string &folder)
{
    MainWindow *host = m_files.window(window);
    // Mientras se elegía, pudo desconectarse o empezar otro lote.
    if (items.empty() || !host || isBusy(window) || !host->remoteTree() || host->remoteProfile() != profile)
        return;
    auto batch = std::make_unique<Batch>();
    batch->transfer = std::make_shared<remote::Transfer>(host->remoteTree()->browser()->another(), direction,
                                                         std::move(items));
    batch->window = window;
    batch->profile = profile;
    batch->folder = folder;
    m_batches[window] = std::move(batch);
    m_ticker.start(std::chrono::milliseconds{100});
    scan(window);
}

void RemoteTransfers::scan(editor::WindowId window)
{
    Batch *batch = find(window);
    if (!batch)
        return;
    batch->job = cutefish::base::runInThread(
        [transfer = batch->transfer] { return transfer->scan(); },
        [this, window](remote::Status status) { scanned(window, status); });
}

void RemoteTransfers::scanned(editor::WindowId window, const remote::Status &status)
{
    Batch *batch = find(window);
    MainWindow *host = m_files.window(window);
    if (!batch || !host)
        return;
    if (batch->transfer->cancelled())
        return finish(window);
    if (status) {
        batch->transfer->apply();
        return step(window);
    }
    if (host->hasDialog()) {
        host->whenNoDialog([this, window, status] { scanned(window, status); });
        return;
    }
    batch->failed = true;
    host->ask(tr("The folder could not be read"), cause(status), {tr("OK")}, [this, window](int) { stop(window); });
}

void RemoteTransfers::step(editor::WindowId window)
{
    Batch *batch = find(window);
    if (!batch)
        return;
    if (batch->transfer->cancelled() || batch->transfer->finished())
        return finish(window);
    struct Result {
        remote::Status status;
        remote::FileInfo source, destination;
    };
    batch->job = cutefish::base::runInThread(
        [transfer = batch->transfer] {
            Result result;
            result.status = transfer->check(result.source, result.destination);
            return result;
        },
        [this, window](Result result) { checked(window, result.status, result.source, result.destination); });
}

void RemoteTransfers::checked(editor::WindowId window, const remote::Status &status,
                              const remote::FileInfo &source, const remote::FileInfo &destination)
{
    Batch *batch = find(window);
    if (!batch)
        return;
    remote::Transfer &transfer = *batch->transfer;
    if (transfer.cancelled())
        return finish(window);
    if (!status)
        return failed(window, cause(status));
    if (destination.folder)
        return failed(window, tr("A folder with that name already exists"));
    if (hasUnsavedTab(*batch))
        return failed(window, tr("It is open with unsaved changes. Save or close it first."));
    if (!destination.exists || transfer.remembered == remote::Transfer::Resolution::Replace)
        return copy(window);
    if (transfer.remembered == remote::Transfer::Resolution::Skip)
        return advance(window);
    conflict(window, source, destination);
}

/// Reemplazar un archivo que se está editando perdería lo escrito, se haya elegido lo que se haya elegido.
bool RemoteTransfers::hasUnsavedTab(const Batch &batch) const
{
    const remote::Transfer &transfer = *batch.transfer;
    if (transfer.direction() == Direction::Upload) {
        for (const editor::DocumentId id : m_files.edits().documents(batch.profile)) {
            if (m_files.edits().path(id) == transfer.item().remote && m_files.isDirty(id))
                return true;
        }
        return false;
    }
    const fs::path target = resolved(transfer.item().local);
    for (const MainWindow *window : m_files.windows()) {
        for (const editor::DocumentId id : m_files.engine().tabs().tabs(window->id())) {
            const editor::Document *document = m_files.engine().document(id);
            if (document && !document->file().path.empty() && m_files.isDirty(id)
                && resolved(document->file().path) == target)
                return true;
        }
    }
    return false;
}

void RemoteTransfers::conflict(editor::WindowId window, const remote::FileInfo &source,
                               const remote::FileInfo &destination)
{
    Batch *batch = find(window);
    MainWindow *host = m_files.window(window);
    if (!batch || !host)
        return;
    if (batch->transfer->cancelled())
        return finish(window);
    if (host->hasDialog()) {
        host->whenNoDialog([this, window, source, destination] { conflict(window, source, destination); });
        return;
    }
    const remote::Transfer &transfer = *batch->transfer;
    const bool upload = transfer.direction() == Direction::Upload;
    const bool several = transfer.count() > 1;
    const std::string path = upload ? transfer.item().remote : transfer.item().local;
    std::string text = path + "\n\n"
        + i18n::format(tr("Local file: {details}"), {{"details", describe(upload ? source : destination)}}) + "\n"
        + i18n::format(tr("Server file: {details}"), {{"details", describe(upload ? destination : source)}});
    if (const int newer = remote::newerSide(source, destination))
        text += "\n\n" + std::string((newer > 0) == upload ? tr("The local file is newer.")
                                                            : tr("The server file is newer."));
    // El último botón es el principal y nunca es «Reemplazar».
    std::vector<std::string> buttons = several
        ? std::vector<std::string>{tr("Cancel"), tr("Replace"), tr("Skip")}
        : std::vector<std::string>{tr("Replace"), tr("Cancel")};
    const int replace = several ? 1 : 0;
    host->ask(i18n::format(tr("“{name}” already exists"), {{"name", remote::fileName(path)}}), text,
              std::move(buttons), [this, window, several, replace](int choice) {
        Batch *current = find(window);
        MainWindow *host = m_files.window(window);
        if (!current || !host)
            return;
        const bool every = several && host->dialogChecked();
        if (choice == replace) {
            if (every)
                current->transfer->remembered = remote::Transfer::Resolution::Replace;
            copy(window);
        } else if (several && choice == 2) {
            if (every)
                current->transfer->remembered = remote::Transfer::Resolution::Skip;
            advance(window);
        } else {
            stop(window);
        }
    }, several ? tr("Apply to all conflicts in this transfer") : std::string());
}

void RemoteTransfers::copy(editor::WindowId window)
{
    Batch *batch = find(window);
    if (!batch)
        return;
    if (batch->transfer->cancelled())
        return finish(window);
    batch->job = cutefish::base::runInThread(
        [transfer = batch->transfer] { return transfer->copy(); },
        [this, window](remote::Status status) {
            Batch *current = find(window);
            if (!current)
                return;
            if (current->transfer->cancelled())
                finish(window);
            else if (status)
                advance(window);
            else
                failed(window, cause(status));
        });
}

void RemoteTransfers::advance(editor::WindowId window, bool failed)
{
    if (Batch *batch = find(window)) {
        batch->transfer->next(failed);
        step(window);
    }
}

void RemoteTransfers::failed(editor::WindowId window, const std::string &reason)
{
    Batch *batch = find(window);
    MainWindow *host = m_files.window(window);
    if (!batch || !host)
        return;
    if (host->hasDialog()) {
        host->whenNoDialog([this, window, reason] { failed(window, reason); });
        return;
    }
    batch->failed = true;
    const remote::Transfer &transfer = *batch->transfer;
    const bool upload = transfer.direction() == Direction::Upload;
    const std::string path = upload ? transfer.item().local : transfer.item().remote;
    const bool more = transfer.hasMore();
    const std::string title = i18n::format(upload ? tr("Could not upload “{name}”")
                                                  : tr("Could not download “{name}”"),
                                           {{"name", remote::fileName(path)}});
    std::vector<std::string> buttons = more ? std::vector<std::string>{tr("Stop"), tr("Continue")}
                                            : std::vector<std::string>{tr("OK")};
    host->ask(title, path + "\n\n" + reason, std::move(buttons), [this, window, more](int choice) {
        if (more && choice == 1)
            advance(window, true);
        else
            stop(window);
    });
}

void RemoteTransfers::stop(editor::WindowId window)
{
    cancel(window);
    finish(window);
}

void RemoteTransfers::finish(editor::WindowId window)
{
    const auto found = m_batches.find(window);
    if (found == m_batches.end())
        return;
    const std::unique_ptr<Batch> batch = std::move(found->second);
    m_batches.erase(found);
    if (m_batches.empty())
        m_ticker.stop();
    publish(window);
    // Se llega desde la función que entrega el trabajo: destruirlo no debe cortarla.
    batch->job.detach();
    const bool succeeded = !batch->transfer->cancelled() && !batch->failed;
    // Aunque se cancele, lo ya copiado está ahí.
    if (batch->transfer->direction() == Direction::Upload) {
        MainWindow *host = m_files.window(window);
        if (host && host->remoteProfile() == batch->profile)
            host->refreshRemoteFolder(batch->folder);
    } else {
        for (MainWindow *host : m_files.windows())
            host->refreshLocalFolder(batch->folder);
    }
    report(*batch, !succeeded);
    for (const auto &done : batch->waiting)
        done(succeeded);
}

void RemoteTransfers::report(const Batch &batch, bool stopped)
{
    const remote::Transfer &transfer = *batch.transfer;
    const std::vector<std::string> missing = stopped && transfer.hasFolders() ? transfer.missing()
                                                                              : std::vector<std::string>();
    MainWindow *host = m_files.window(batch.window);
    if ((missing.empty() && transfer.skipped().empty()) || !host || host->remoteProfile() != batch.profile)
        return;
    std::string text;
    const auto list = [&text](const std::string &title, const std::vector<std::string> &paths) {
        if (paths.empty())
            return;
        text += (text.empty() ? "" : "\n\n") + i18n::format(title, {{"count", std::to_string(paths.size())}});
        for (std::size_t i = 0; i < paths.size() && i < 5; ++i)
            text += "\n" + paths[i];
        if (paths.size() > 5)
            text += "\n…";
    };
    list(tr("Not copied: {count}"), missing);
    list(tr("Skipped links and invalid names: {count}"), transfer.skipped());
    host->ask(tr("Some items were not copied"), text, {tr("OK")}, [](int) {});
}
