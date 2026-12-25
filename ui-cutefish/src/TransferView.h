#pragma once

#include "ui/view.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace cutefish::ui {
class Label;
}

class ClearButton;

/// Cómo va el lote de una ventana, tal como se enseña.
struct TransferProgress {
    bool upload = false;
    std::string name;
    /// Desde 1.
    std::size_t file = 1, count = 1;
    /// Bytes del archivo en curso; el total es 0 mientras no se conoce.
    std::uint64_t done = 0, total = 0;
    bool cancelling = false;

    bool operator==(const TransferProgress &) const = default;
};

/// El indicador de «Subir archivos…» y «Descargar en…»: en dos líneas al pie de la barra lateral o, con ella
/// oculta, mínimo en la barra de estado.
class TransferView final : public cutefish::ui::View {
public:
    enum class Place { Sidebar, Status };
    static constexpr double kSidebarHeight = 46;

    explicit TransferView(Place place);

    void show(const std::optional<TransferProgress> &progress);
    std::function<void()> onCancel;

    cutefish::ui::SizeF sizeHint() const override;
    bool acceptsPointer() const override { return true; }

protected:
    void layout() override;
    void paint(cutefish::ui::Painter &painter) override;

private:
    class Ring;

    void updateText();

    Place m_place;
    Ring *m_ring;
    cutefish::ui::Label *m_title;
    cutefish::ui::Label *m_detail;
    ClearButton *m_cancel;
    std::optional<TransferProgress> m_progress;
};
