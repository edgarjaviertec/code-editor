#pragma once

#include <memory>

namespace cutefish::ui {
class Window;
}

/// Los dibujos de servidor, «+» y «−».
void registerServerGlyphs();

/// Administrar servidores: la lista, con buscador, y el formulario en otro diálogo. Los perfiles y las
/// contraseñas son los mismos para todas las ventanas y se leen la primera vez que se abre.
class ServersDialog {
public:
    ServersDialog();
    ~ServersDialog();

    /// Abre la lista sobre «parent» o, si ya está abierta, la trae al frente.
    void open(cutefish::ui::Window &parent);
    void close();

private:
    class List;
    std::unique_ptr<List> m_list;
};
