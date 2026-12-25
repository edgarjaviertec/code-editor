#pragma once

#include <functional>
#include <memory>
#include <string>

namespace cutefish::ui {
struct Color;
class View;
class Window;
}

/// El globo con el motivo de un error, debajo de su campo y con su flecha; encima si no cabe en la ventana. Como en
/// macOS. El borde rojo lo pinta el campo.
/// Va en una ventana emergente sin captura: no quita el teclado y puede salirse de la del campo.
class FieldError {
public:
    FieldError();
    ~FieldError();

    /// Si el campo tiene el foco: sin él no hay globo, y el campo llama a `hide` al perderlo y a `restore` al
    /// recuperarlo. Sin función, el globo se ve siempre.
    std::function<bool()> focused;

    /// El rojo del borde: el de un campo sin foco es más suave.
    static cutefish::ui::Color edge(bool focused);

    /// Con un motivo vacío, se quita.
    void show(cutefish::ui::View &field, const std::string &message);
    /// Quita el globo y conserva el motivo: hace falta antes de destruir o cambiar la ventana del campo.
    void hide();
    /// Vuelve a ponerlo donde esté ahora el campo.
    void restore();
    const std::string &message() const { return m_message; }

private:
    void place();

    cutefish::ui::View *m_field = nullptr;
    std::string m_message;
    int m_timer = -1;
    std::unique_ptr<cutefish::ui::Window> m_popup;
};
