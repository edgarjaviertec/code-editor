#pragma once

#include "editor/Remote.hpp"
#include "editor/TabModel.hpp"

#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

/// Carpeta virtual de solo lectura con lo que se arrastra del servidor hacia fuera: quien recibe copia rutas
/// locales, y cada archivo se descarga cuando lo abre, no antes. Es privada del usuario, se monta con FUSE en
/// el primer arrastre y se desmonta al destruirse.
class DragOut {
public:
    /// La descarga de un arrastre, para enseñarla como las demás transferencias.
    struct Progress {
        std::string name;
        /// Desde 1. En una carpeta solo cuenta lo que quien copia ya ha listado.
        std::size_t file = 1, count = 1;
        std::uint64_t done = 0, total = 0;
        bool cancelling = false;
    };


    /// Desmonta lo que dejara un cierre inesperado.
    DragOut();
    ~DragOut();

    /// Se llama desde el hilo de la interfaz y no toca la red. «session» queda solo para este arrastre.
    /// Devuelve la ruta local que entregar, o nada si no se puede montar.
    std::optional<std::string> add(std::unique_ptr<editor::remote::Session> session, const std::string &path,
                                   const editor::remote::Entry &entry, editor::WindowId window);
    /// Vacío si esa ventana no tiene nada copiándose o aún es pronto para enseñarlo.
    std::optional<Progress> progress(editor::WindowId window) const;
    /// Lo que se esté copiando de esa ventana falla en quien lo recibe. Devuelve lo que faltó de las carpetas.
    std::vector<std::string> cancel(editor::WindowId window);
    /// Esa ventana tiene algo copiándose, se enseñe ya o no.
    bool copying(editor::WindowId window) const;
    /// Algún arrastre sigue copiando, o acaba de terminar un archivo y faltan más.
    bool active() const;
    /// Empieza a copiarse algo. Se llama desde el hilo del montaje y se fija antes del primer «add».
    std::function<void()> onActivity;
    bool contains(const std::string &local) const;
    /// Hay un archivo abierto: alguien lo está copiando.
    bool busy() const;

private:
    struct Mount;
    std::unique_ptr<Mount> m_mount;
    bool m_unavailable = false;
};
