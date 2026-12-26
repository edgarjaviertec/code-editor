#include "FileActions.h"

#include "MainWindow.h"
#include "base/i18n.h"
#include "base/event_loop.h"
#include "editor/Document.hpp"
#include "ui/application.h"

#include <algorithm>
#include <filesystem>
#include <utility>

namespace i18n = cutefish::i18n;
using i18n::tr;

std::string errorText(const std::error_code &ec)
{
    if (ec.category() != editor::make_error_code(editor::FileError::Binary).category())
        return ec.message();
    switch (static_cast<editor::FileError>(ec.value())) {
    case editor::FileError::NotRegularFile: return tr("Not a regular file");
    case editor::FileError::Binary: return tr("The file appears to be binary");
    case editor::FileError::InvalidUtf8: return tr("The file is not valid UTF-8");
    case editor::FileError::MixedLineEndings: return tr("The file mixes LF and CRLF line endings");
    case editor::FileError::Conflict: return tr("The file changed on disk or already exists");
    case editor::FileError::AlreadyOpen: return tr("The destination is already open in another document");
    case editor::FileError::NoPath: return tr("The document has no path yet");
    case editor::FileError::Undecodable: return tr("The file is not valid in that encoding");
    case editor::FileError::Unencodable: return tr("Some characters cannot be represented in the chosen encoding");
    case editor::FileError::Unsaved: return tr("The document has unsaved changes");
    }
    return ec.message();
}

namespace {

std::string name(const std::string &path)
{
    return std::filesystem::path(path).filename().string();
}

}

FileActions::FileActions(editor::EditorEngine &engine)
    : m_engine(engine)
{
}

FileActions::~FileActions()
{
    // Los resultados pendientes se descartan antes de que falten las ventanas.
    m_jobs.clear();
}

MainWindow &FileActions::newEmptyWindow()
{
    const editor::WindowId id = ++m_lastWindow;
    auto &slot = m_windows[id];
    slot = std::make_unique<MainWindow>(*this, id);
    return *slot;
}

MainWindow &FileActions::newWindow()
{
    MainWindow &created = newEmptyWindow();
    newTab(created);
    return created;
}

MainWindow *FileActions::window(editor::WindowId id) const
{
    const auto found = m_windows.find(id);
    return found == m_windows.end() ? nullptr : found->second.get();
}

MainWindow *FileActions::windowOf(editor::DocumentId id) const
{
    const auto owner = m_engine.tabs().owner(id);
    return owner ? window(*owner) : nullptr;
}

std::vector<MainWindow *> FileActions::windows() const
{
    std::vector<MainWindow *> all;
    for (const auto &[id, window] : m_windows)
        all.push_back(window.get());
    return all;
}

void FileActions::removeWindow(editor::WindowId id)
{
    m_transfers.cancel(id);
    if (MainWindow *gone = window(id)) {
        gone->closePalette();
        gone->window().hide();
    }
    cutefish::base::EventLoop::current()->post([this, id] {
        m_windows.erase(id);
        if (m_windows.empty())
            ui::Application::instance()->quit();
    });
}

void FileActions::newTab(MainWindow &window)
{
    const editor::DocumentId id = m_engine.newDocument("");
    m_engine.tabs().attach(window.id(), id);
    window.sync();
    window.selectDocument(id);
}

bool FileActions::isBlank(editor::DocumentId id) const
{
    const editor::Document *document = m_engine.document(id);
    return document && document->file().path.empty() && document->revision() == 0;
}

bool FileActions::modified(editor::DocumentId id) const
{
    const editor::Document *document = m_engine.document(id);
    return document && document->modified();
}

void FileActions::run(editor::FileRequest request, std::function<void(editor::FileResult)> then)
{
    const std::uint64_t job = ++m_lastJob;
    m_jobs[job] = cutefish::base::runInThread(
        [request = std::move(request)] { return editor::EditorEngine::perform(request); },
        [this, job, then = std::move(then)](editor::FileResult result) {
            m_jobs.erase(job);
            then(std::move(result));
        });
}

void FileActions::open(const std::vector<std::string> &paths, MainWindow &target,
                       std::function<void(editor::DocumentId)> then)
{
    const editor::WindowId targetId = target.id();
    for (const std::string &path : paths) {
        std::error_code ignored;
        if (std::filesystem::is_directory(path, ignored)) {
            target.addFolder(path);
            continue;
        }
        const editor::DocumentId current = target.currentDocument();
        const editor::DocumentId blank = isBlank(current) ? current : 0;
        run(m_engine.prepareOpen(path), [this, path, targetId, blank, then](editor::FileResult result) {
            std::error_code ec;
            const editor::DocumentId id = m_engine.finish(std::move(result), ec);
            // La ventana que lo pidió pudo cerrarse mientras se leía.
            MainWindow *host = window(targetId);
            if (!host && !m_windows.empty())
                host = m_windows.begin()->second.get();
            if (ec) {
                if (host)
                    host->report(i18n::format(tr("Could not open “{name}”"), {{"name", name(path)}}), errorText(ec));
                return;
            }
            if (MainWindow *owner = windowOf(id)) {
                owner->selectDocument(id);
                owner->window().activate();
                if (then)
                    then(id);
                return;
            }
            if (!host)
                host = &newEmptyWindow();
            m_engine.tabs().attach(host->id(), id);
            // Pudo dejar de estar vacía mientras se leía.
            if (blank != 0 && isBlank(blank) && windowOf(blank) == host) {
                m_wrapStates.erase(blank);
                m_engine.close(blank, true);
            }
            host->sync();
            host->selectDocument(id);
            host->show();
            if (then)
                then(id);
        });
    }
}

void FileActions::loadPreview(const std::filesystem::path &path, std::function<bool()> current,
                              std::function<void(editor::DocumentId)> done)
{
    // El motor devuelve el documento que ya tenga con ese archivo, con sus cambios.
    run(m_engine.prepareOpen(path), [this, current = std::move(current), done = std::move(done)](editor::FileResult result) {
        if (!current())
            return;
        std::error_code ec;
        const editor::DocumentId id = m_engine.finish(std::move(result), ec);
        done(ec ? 0 : id);
    });
}

void FileActions::releasePreview(editor::DocumentId id)
{
    if (m_engine.tabs().owner(id))
        return;
    if (m_engine.close(id, false))
        m_wrapStates.erase(id);
}

void FileActions::previewEdited(editor::DocumentId id, MainWindow &host)
{
    if (MainWindow *owner = windowOf(id)) {
        owner->previewChanged(id);
        return;
    }
    m_engine.tabs().attach(host.id(), id);
    host.sync();
}

void FileActions::save(editor::DocumentId id, Done done)
{
    const editor::Document *document = m_engine.document(id);
    if (!document) {
        if (done)
            done(false);
        return;
    }
    // Sin cambios pero sin publicar: la copia ya está al día.
    if (m_edits.isRemote(id) && !document->modified()) {
        // Sin nada pendiente no se sube: cambiaría la fecha y el dueño del archivo del servidor.
        if (m_edits.isUnsent(id))
            m_edits.upload(id, std::move(done));
        else if (done)
            done(true);
    } else if (document->file().path.empty())
        saveAs(id, std::move(done));
    else
        write(id, document->file().path.string(), false, std::move(done));
}

void FileActions::saveAll(const MainWindow &window)
{
    std::vector<editor::DocumentId> pending;
    for (editor::DocumentId id : m_engine.tabs().tabs(window.id()))
        if (isDirty(id))
            pending.push_back(id);
    savePending(std::move(pending));
}

void FileActions::savePending(std::vector<editor::DocumentId> pending)
{
    if (pending.empty())
        return;
    const editor::DocumentId id = pending.front();
    pending.erase(pending.begin());
    save(id, [this, pending = std::move(pending)](bool saved) {
        if (saved)
            savePending(pending);
    });
}

struct FileActions::Replacing {
    Replacement request;
    editor::WindowId host;
    Replaced done;
    std::size_t next = 0;
    std::size_t count = 0;
    std::vector<std::filesystem::path> failed;
};

void FileActions::replaceInFiles(Replacement replacement, editor::WindowId host, Replaced done)
{
    replaceNext(std::make_shared<Replacing>(Replacing{std::move(replacement), host, std::move(done), 0, 0, {}}));
}

void FileActions::replaceNext(std::shared_ptr<Replacing> state)
{
    if (state->next == state->request.files.size()) {
        state->done(state->count, std::move(state->failed));
        return;
    }
    const std::filesystem::path path = state->request.files[state->next++];
    loadPreview(path, [] { return true; }, [this, state, path](editor::DocumentId id) {
        MainWindow *host = window(state->host);
        editor::Document *document = id ? m_engine.document(id) : nullptr;
        std::size_t count = 0;
        bool failed = !document || !host;
        if (!failed) {
            try {
                const editor::Searcher search(state->request.query, state->request.options, {},
                                              editor::Searcher::kInteractiveBudget);
                if (const auto &only = state->request.only) {
                    // Cambió desde la búsqueda: no se toca.
                    failed = only->row.line >= document->buffer().lineCount()
                        || !only->stillMatches(document->buffer().line(only->row.line));
                    if (!failed)
                        document->setSelections({{{{only->row.line, only->column()},
                                                   {only->row.endLine, only->row.endColumn}}}, 0});
                }
                if (!failed)
                    count = document->replaceMatches(search, state->request.text, !state->request.only, {});
            } catch (const std::exception &) {
                failed = true;
            }
        }
        if (failed)
            state->failed.push_back(path);
        state->count += count;
        if (count > 0)
            previewEdited(id, *host);
        else if (id && id != state->request.previewed)
            releasePreview(id);
        replaceNext(state);
    });
}

void FileActions::saveAs(editor::DocumentId id, Done done)
{
    MainWindow *host = windowOf(id);
    const editor::Document *document = m_engine.document(id);
    if (!host || !document) {
        if (done)
            done(false);
        return;
    }
    const std::string current = document->file().path.string();
    host->selectDocument(id);
    host->chooseSavePath(current.empty() ? tr("Untitled.txt") : current,
                         [this, id, current, done = std::move(done)](const std::string &path) {
        if (path.empty()) {
            if (done)
                done(false);
            return;
        }
        // El selector ya preguntó si se reemplaza otro archivo; el propio se sigue comprobando.
        write(id, path, path != current, done);
    });
}

void FileActions::write(editor::DocumentId id, const std::string &path, bool overwrite, Done done)
{
    // Un segundo guardado a la vez daría un conflicto falso.
    if (!m_engine.document(id) || m_saving.count(id)) {
        if (done)
            done(false);
        return;
    }
    m_saving.insert(id);
    run(m_engine.prepareSave(id, path, overwrite), [this, id, path, done = std::move(done)](editor::FileResult result) {
        m_saving.erase(id);
        std::error_code ec;
        m_engine.finish(std::move(result), ec);
        MainWindow *host = windowOf(id);
        if (host)
            host->sync();
        if (ec == editor::FileError::Conflict && host) {
            host->ask(i18n::format(tr("“{name}” changed on disk"), {{"name", name(path)}}),
                      tr("Overwriting discards what is in the file now; reloading discards your unsaved changes."),
                      {tr("Cancel"), tr("Reload"), tr("Overwrite")}, [this, id, path, done](int choice) {
                if (choice == 2) {
                    write(id, path, true, done);
                } else if (choice == 1) {
                    // Lo que hay en el disco es lo que queda: no hay nada pendiente que guardar.
                    MainWindow *current = windowOf(id);
                    const bool reloaded = current && current->reloadFromDisk(id);
                    if (done)
                        done(reloaded);
                } else if (done) {
                    done(false);
                }
            });
            return;
        }
        if (ec && host)
            host->report(i18n::format(tr("Could not save “{name}”"), {{"name", name(path)}}), errorText(ec));
        if (!ec) {
            // Guardado con otro nombre: ya es un archivo local.
            if (path != m_edits.local(id)) {
                m_edits.forget(id);
                if (MainWindow *current = windowOf(id))
                    current->sync();
            }
            if (m_edits.isRemote(id))
                return m_edits.upload(id, done);
        }
        if (done)
            done(!ec);
    });
}

void FileActions::confirm(editor::DocumentId id, Done done)
{
    MainWindow *host = windowOf(id);
    if (!host || !isDirty(id)) {
        done(true);
        return;
    }
    host->selectDocument(id);
    host->window().activate();
    // Lo que ya va en camino no se puede descartar: se espera y luego se pregunta por el resto.
    if (m_edits.isUploading(id)) {
        askWhileUploading(id, [this, id, done](bool wait) {
            if (!wait)
                return done(false);
            m_edits.whenUploaded(id, [this, id, done](bool published) {
                if (published)
                    confirm(id, done);
                else
                    done(false);
            });
        });
        return;
    }
    host->ask(i18n::format(tr("Save changes to “{name}”?"), {{"name", host->title(id)}}),
              m_edits.isRemote(id)
                  ? i18n::format(tr("It will be uploaded to {name}."), {{"name", m_edits.server(id)}})
                  : std::string(tr("If you discard them, they cannot be recovered.")),
              {tr("Discard"), tr("Cancel"), tr("Save")}, [this, id, done](int choice) {
        if (choice == 0)
            done(true);
        else if (choice == 2)
            // Lo tecleado mientras se guardaba impide cerrar.
            save(id, [this, id, done](bool saved) { done(saved && !isDirty(id)); });
        else
            done(false);
    });
}

void FileActions::askWhileUploading(editor::DocumentId id, Done done)
{
    MainWindow *host = windowOf(id);
    if (!host)
        return done(false);
    host->selectDocument(id);
    host->window().activate();
    host->ask(i18n::format(tr("“{name}” is being uploaded."), {{"name", host->title(id)}}),
              tr("You can close it when it finishes."), {tr("Don’t Close"), tr("Close When Done")},
              [done](int choice) { done(choice == 1); });
}

void FileActions::confirmAll(std::vector<editor::DocumentId> pending, Done done)
{
    if (pending.empty()) {
        done(true);
        return;
    }
    const editor::DocumentId id = pending.front();
    pending.erase(pending.begin());
    confirm(id, [this, pending = std::move(pending), done](bool proceed) {
        if (proceed)
            confirmAll(pending, done);
        else
            done(false);
    });
}

void FileActions::discard(editor::DocumentId id)
{
    MainWindow *host = windowOf(id);
    m_wrapStates.erase(id);
    if (!m_engine.close(id, true) || !host)
        return;
    m_edits.forget(id);
    host->sync();
    if (m_engine.tabs().tabs(host->id()).empty())
        removeWindow(host->id());
}

void FileActions::closeDocument(editor::DocumentId id)
{
    // Con conexión, la última pestaña se sustituye por una vacía.
    MainWindow *host = windowOf(id);
    const bool keep = host && host->isConnected() && m_engine.tabs().tabs(host->id()).size() == 1;
    if (keep && isBlank(id))
        return;
    confirm(id, [this, id](bool proceed) {
        if (!proceed)
            return;
        MainWindow *host = windowOf(id);
        if (host && host->isConnected() && m_engine.tabs().tabs(host->id()).size() == 1)
            newTab(*host);
        discard(id);
    });
}

void FileActions::askDuringTransfer(editor::WindowId id, const std::string &proceed, const std::string &stay,
                                    Done done)
{
    MainWindow *host = window(id);
    if (!host)
        return done(false);
    host->window().activate();
    host->ask(tr("A transfer is in progress"), tr("You can continue when it finishes."), {stay, proceed},
              [this, id, done](int choice) {
                  if (choice == 1)
                      m_transfers.whenFinished(id, done);
              });
}

void FileActions::askDuringDrag(editor::WindowId id, const std::string &proceed, const std::string &stay,
                                std::function<void()> then)
{
    MainWindow *host = window(id);
    if (!host)
        return;
    host->window().activate();
    host->ask(tr("A transfer is in progress"), tr("You can continue when it finishes."), {stay, proceed},
              [this, id, then](int choice) {
                  if (choice != 1)
                      return;
                  if (!m_dragOut.copying(id))
                      return then();
                  m_dragWaiting[id] = then;
              });
}

std::optional<std::string> FileActions::startDrag(std::unique_ptr<editor::remote::Session> session,
                                                  const std::string &path, const editor::remote::Entry &entry,
                                                  editor::WindowId window)
{
    if (!m_dragOut.onActivity) {
        // El aviso llega desde el hilo del montaje: el reloj se arranca en el de la interfaz.
        m_dragOut.onActivity = [this, loop = cutefish::base::EventLoop::current()->handle()] {
            loop.post([this] { m_dragTicker.start(std::chrono::milliseconds{100}); });
        };
        m_dragTicker.onTimeout = [this] {
            const bool running = m_dragOut.active();
            for (const editor::WindowId id : m_dragWindows)
                publishTransfer(id);
            std::vector<std::function<void()>> ready;
            std::erase_if(m_dragWaiting, [this, &ready](const auto &waiting) {
                if (m_dragOut.copying(waiting.first))
                    return false;
                ready.push_back(waiting.second);
                return true;
            });
            for (const auto &then : ready)
                then();
            if (!running)
                m_dragTicker.stop();
        };
    }
    m_dragWindows.insert(window);
    return m_dragOut.add(std::move(session), path, entry, window);
}

void FileActions::publishTransfer(editor::WindowId id)
{
    MainWindow *host = window(id);
    if (!host)
        return;
    std::optional<TransferProgress> shown = m_transfers.progress(id);
    if (const auto drag = shown ? std::nullopt : m_dragOut.progress(id))
        shown = TransferProgress{false, drag->name, drag->file, drag->count, drag->done, drag->total,
                                 drag->cancelling};
    host->setTransfer(shown);
}

void FileActions::cancelTransfer(editor::WindowId id)
{
    // Se cancela lo que se está enseñando.
    if (m_transfers.progress(id)) {
        m_transfers.cancel(id);
        return;
    }
    const std::vector<std::string> missing = m_dragOut.cancel(id);
    publishTransfer(id);
    MainWindow *host = window(id);
    if (missing.empty() || !host)
        return;
    // El mismo aviso que deja un lote cancelado.
    std::string text = i18n::format(tr("Not copied: {count}"), {{"count", std::to_string(missing.size())}});
    for (std::size_t i = 0; i < missing.size() && i < 5; ++i)
        text += "\n" + missing[i];
    if (missing.size() > 5)
        text += "\n…";
    host->ask(tr("Some items were not copied"), text, {tr("OK")}, [](int) {});
}

bool FileActions::confirmDragCopy(editor::WindowId id, std::function<void()> then)
{
    MainWindow *host = window(id);
    if (m_abandonDrag || !m_dragOut.busy() || !host)
        return false;
    host->ask(tr("A file is still being copied"), tr("Quitting now would leave the copy incomplete."),
              {tr("Quit Anyway"), tr("Don’t Quit")}, [this, then](int choice) {
                  if (choice == 0) {
                      m_abandonDrag = true;
                      then();
                  }
              });
    return true;
}

void FileActions::closeWindow(editor::WindowId id)
{
    // Con la última ventana se va la aplicación.
    if (m_windows.size() == 1 && confirmDragCopy(id, [this, id] { closeWindow(id); }))
        return;
    // La copia seguiría, pero ya sin indicador ni forma de cancelarla.
    if (m_windows.size() > 1 && m_dragOut.copying(id)) {
        askDuringDrag(id, tr("Close When Done"), tr("Don’t Close"), [this, id] { closeWindow(id); });
        return;
    }
    // Con la ventana se va la conexión, y el lote con ella.
    if (m_transfers.isBusy(id)) {
        askDuringTransfer(id, tr("Close When Done"), tr("Don’t Close"), [this, id](bool succeeded) {
            if (succeeded)
                closeWindow(id);
        });
        return;
    }
    // No se cierra nada hasta tener todas las respuestas.
    confirmAll(m_engine.tabs().tabs(id), [this, id](bool proceed) {
        if (!proceed)
            return;
        for (const editor::DocumentId document : m_engine.tabs().tabs(id)) {
            m_wrapStates.erase(document);
            m_engine.close(document, true);
            m_edits.forget(document);
        }
        removeWindow(id);
    });
}

void FileActions::disconnect(editor::WindowId id, std::function<void()> then)
{
    MainWindow *host = window(id);
    if (!host || !host->isConnected()) {
        if (then)
            then();
        return;
    }
    if (m_dragOut.copying(id)) {
        askDuringDrag(id, tr("Disconnect When Done"), tr("Stay Connected"), [this, id, then] { disconnect(id, then); });
        return;
    }
    if (m_transfers.isBusy(id)) {
        askDuringTransfer(id, tr("Disconnect When Done"), tr("Stay Connected"), [this, id, then](bool succeeded) {
            if (succeeded)
                disconnect(id, then);
        });
        return;
    }
    const std::string profile = host->remoteProfile();
    // Cancelar en cualquiera deja todo como está; lo ya guardado queda publicado.
    confirmAll(m_edits.documents(profile), [this, id, profile, then](bool proceed) {
        MainWindow *host = window(id);
        if (!proceed || !host)
            return;
        const std::vector<editor::DocumentId> remotes = m_edits.documents(profile);
        const auto tabs = m_engine.tabs().tabs(id);
        // La ventana no se cierra con su última pestaña remota: queda una vacía.
        if (std::all_of(tabs.begin(), tabs.end(), [&remotes](editor::DocumentId tab) {
                return std::find(remotes.begin(), remotes.end(), tab) != remotes.end();
            }))
            newTab(*host);
        for (const editor::DocumentId document : remotes)
            discard(document);
        host->dropConnection();
        if (then)
            then();
    });
}

void FileActions::quit()
{
    if (!m_windows.empty() && confirmDragCopy(m_windows.begin()->first, [this] { quit(); }))
        return;
    // Primero terminan las subidas; después se pregunta por lo que quede.
    if (const auto uploading = m_edits.uploadingDocument()) {
        askWhileUploading(*uploading, [this](bool wait) {
            if (!wait)
                return;
            if (m_edits.isUploading())
                m_edits.whenIdle = [this] { quit(); };
            else
                quit();
        });
        return;
    }
    if (const editor::WindowId busy = m_transfers.busyWindow()) {
        askDuringTransfer(busy, tr("Quit When Done"), tr("Don’t Quit"), [this](bool succeeded) {
            if (succeeded)
                quit();
        });
        return;
    }
    std::vector<editor::DocumentId> all;
    for (const auto &[id, window] : m_windows) {
        const auto tabs = m_engine.tabs().tabs(id);
        all.insert(all.end(), tabs.begin(), tabs.end());
    }
    confirmAll(std::move(all), [this](bool proceed) {
        // Con un guardado en marcha no se sale: se perdería.
        if (proceed && m_saving.empty() && !m_edits.isUploading() && !m_transfers.busyWindow())
            ui::Application::instance()->quit();
    });
}
