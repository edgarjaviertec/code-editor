#pragma once

#include "base/thread_pool.h"
#include "editor/RemoteOperation.hpp"
#include "editor/TabModel.hpp"

#include <list>
#include <string>

class FileActions;
class MainWindow;

enum class RemoteAction { NewFile, NewFolder, Rename, Duplicate, Delete, CopyPath };

/// Las órdenes del menú que cambian algo en el servidor. Todo se llama desde el hilo de la interfaz.
class RemoteOperations {
public:
    explicit RemoteOperations(FileActions &files)
        : m_files(files)
    {
    }

    /// Con la carpeta de destino en «nuevo», y la fila elegida en lo demás.
    void perform(RemoteAction action, const std::string &path, MainWindow &window);

private:
    void ask(RemoteAction action, const std::string &path, const std::string &value, editor::WindowId window,
             const std::string &error = {});
    void named(RemoteAction action, const std::string &path, const std::string &name, editor::WindowId window);
    void confirmDelete(const std::string &path, MainWindow &window);
    void run(editor::remote::Operation::Kind kind, RemoteAction action, const std::string &path,
             const std::string &target, const std::string &folder, editor::WindowId window);

    FileActions &m_files;
    std::list<cutefish::base::Job> m_jobs;
};
