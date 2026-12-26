#pragma once

#include "TransferView.h"
#include "base/thread_pool.h"
#include "base/timer.h"
#include "editor/RemoteTransfer.hpp"
#include "editor/TabModel.hpp"

#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

class FileActions;
class MainWindow;

/// Subidas y descargas de archivos y carpetas: un lote a la vez por ventana, archivo por archivo. Todo se llama desde
/// el hilo de la interfaz.
class RemoteTransfers {
public:
    explicit RemoteTransfers(FileActions &files);

    void upload(const std::string &folder, MainWindow &window);
    void uploadFolder(const std::string &folder, MainWindow &window);
    /// Lo soltado en el árbol remoto.
    void upload(const std::vector<std::string> &paths, const std::string &folder, MainWindow &window);
    void download(const std::string &path, MainWindow &window);

    bool isBusy(editor::WindowId window) const { return m_batches.count(window) != 0; }
    /// La ventana de algún lote en marcha; 0 si no hay.
    editor::WindowId busyWindow() const { return m_batches.empty() ? 0 : m_batches.begin()->first; }
    /// «done» recibe true si terminó bien. Sin nada en marcha, se llama enseguida.
    void whenFinished(editor::WindowId window, std::function<void(bool)> done);
    void cancel(editor::WindowId window);
    /// Lo que hay que enseñar del lote de esa ventana; vacío si no hay o aún es pronto.
    std::optional<TransferProgress> progress(editor::WindowId window) const;

private:
    struct Batch {
        std::shared_ptr<editor::remote::Transfer> transfer;
        editor::WindowId window = 0;
        std::string profile;
        /// La carpeta de destino, que se actualiza al terminar.
        std::string folder;
        cutefish::base::Job job;
        bool failed = false;
        std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
        std::vector<std::function<void(bool)>> waiting;
    };

    bool refuseIfBusy(MainWindow &window);
    void send(const std::vector<std::string> &paths, const std::string &folder, editor::WindowId window,
              const std::string &profile);
    void start(editor::remote::Transfer::Direction direction, std::vector<editor::remote::Transfer::Item> items,
               editor::WindowId window, const std::string &profile, const std::string &folder);
    void scan(editor::WindowId window);
    void scanned(editor::WindowId window, const editor::remote::Status &status);
    void step(editor::WindowId window);
    void checked(editor::WindowId window, const editor::remote::Status &status,
                 const editor::remote::FileInfo &source, const editor::remote::FileInfo &destination);
    bool hasUnsavedTab(const Batch &batch) const;
    void conflict(editor::WindowId window, const editor::remote::FileInfo &source,
                  const editor::remote::FileInfo &destination);
    void copy(editor::WindowId window);
    void advance(editor::WindowId window, bool failed = false);
    void failed(editor::WindowId window, const std::string &reason);
    void stop(editor::WindowId window);
    void finish(editor::WindowId window);
    /// Lo omitido y, si el lote no terminó, lo que faltó por copiar de sus carpetas.
    void report(const Batch &batch, bool stopped);
    void publish(editor::WindowId window);
    /// El lote de esa ventana, si sigue siendo ese.
    Batch *find(editor::WindowId window);

    FileActions &m_files;
    cutefish::base::Timer m_ticker;
    std::map<editor::WindowId, std::unique_ptr<Batch>> m_batches;
};
