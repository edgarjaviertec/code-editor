#pragma once

#include "editor/Connections.hpp"
#include "editor/Profiles.hpp"

#include <cstdlib>
#include <filesystem>
#include <functional>

/// Los perfiles, sus contraseñas y qué ventana tiene cada uno: lo mismo para todas. Se lee al usarlo.
struct RemoteStore {
    static std::filesystem::path folder()
    {
        const char *config = std::getenv("XDG_CONFIG_HOME");
        if (config && *config == '/')
            return std::filesystem::path(config) / EDITOR_EXECUTABLE;
        const char *home = std::getenv("HOME");
        return std::filesystem::path(home ? home : "/") / ".config" / EDITOR_EXECUTABLE;
    }

    editor::remote::ProfileStore profiles{folder() / "servers.ini"};
    editor::remote::FileSecretStore secrets{folder() / "passwords", editor::remote::machineId()};
    editor::remote::Passwords passwords{secrets};
    bool readable = profiles.load();
    editor::remote::Connections connections;
    /// Trae al frente la ventana que tiene una conexión.
    std::function<void(editor::remote::Connections::Window)> showWindow;

    static RemoteStore &shared()
    {
        static RemoteStore instance;
        return instance;
    }
};
