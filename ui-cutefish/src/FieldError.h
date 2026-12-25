#pragma once

#include <memory>
#include <string>

namespace cutefish::ui {
class View;
class Window;
}

/// El globo con el motivo de un error, sobre su campo o debajo, como en macOS. El borde rojo lo pinta el campo.
/// Va en una ventana emergente sin captura: no quita el teclado y puede salirse de la del campo.
class FieldError {
public:
    FieldError();
    ~FieldError();

    /// Con un motivo vacío, se quita. Con «warning» va en amarillo: avisa de algo que no impide seguir.
    void show(cutefish::ui::View &field, const std::string &message, bool below = false, bool warning = false);
    /// Quita el globo y conserva el motivo: hace falta antes de destruir o cambiar la ventana del campo.
    void hide();
    /// Vuelve a ponerlo donde esté ahora el campo.
    void restore();
    const std::string &message() const { return m_message; }

private:
    void place();

    cutefish::ui::View *m_field = nullptr;
    std::string m_message;
    bool m_below = false;
    bool m_warning = false;
    int m_timer = -1;
    std::unique_ptr<cutefish::ui::Window> m_popup;
};
