#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>

namespace editor::remote {

/// Qué ventana tiene cada perfil: un perfil está en una sola ventana y una ventana tiene un solo perfil.
/// Las ventanas las numera la interfaz. Se usa solo desde su hilo.
class Connections {
public:
    using Window = std::uint64_t;

    /// Se reserva antes de conectar, para que no se abra dos veces mientras conecta. False si el perfil está
    /// en otra ventana o la ventana tiene otro: la interfaz lleva al frente la primera o desconecta antes.
    bool reserve(const std::string &profile, Window window)
    {
        const auto owner = windowOf(profile);
        const auto held = profileOf(window);
        if ((owner && *owner != window) || (held && *held != profile))
            return false;
        m_windows[profile] = window;
        return true;
    }

    /// Al desconectar, al fallar la conexión o al cerrar la ventana.
    void release(Window window)
    {
        std::erase_if(m_windows, [window](const auto &entry) { return entry.second == window; });
    }

    std::optional<Window> windowOf(const std::string &profile) const
    {
        const auto found = m_windows.find(profile);
        if (found == m_windows.end())
            return std::nullopt;
        return found->second;
    }

    std::optional<std::string> profileOf(Window window) const
    {
        for (const auto &[profile, owner] : m_windows) {
            if (owner == window)
                return profile;
        }
        return std::nullopt;
    }

private:
    std::map<std::string, Window> m_windows;
};

}
