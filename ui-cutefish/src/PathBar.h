#pragma once

#include "ui/view.h"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace editor::remote {
class Tree;
}

namespace cutefish::ui {
class Icon;
class Label;
class Window;
}

/// Un nivel de la ruta del documento. El del archivo no tiene carpeta.
struct PathSegment {
    std::string title;
    std::string icon;
    std::string folder;
    bool operator==(const PathSegment &) const = default;
};

/// La ruta del documento: en este equipo, o dentro de la conexión con un perfil.
struct PathTrail {
    std::vector<PathSegment> segments;
    std::string file;
    /// Vacío en los archivos de este equipo.
    std::string profile;
    bool operator==(const PathTrail &) const = default;

    /// Desde la carpeta personal si el archivo está dentro; si no, desde la raíz del disco.
    static PathTrail local(const std::string &file);
    /// El perfil, la carpeta conectada y lo que cuelga de ella. `root` vacía si no hay conexión.
    static PathTrail remote(const std::string &file, const std::string &profile, const std::string &server,
                            const std::string &root);
};

/// Una fila del panel. `note` es el aviso de carpeta vacía, en lectura o que no se pudo leer.
struct PathRow {
    std::string path;
    std::string name;
    int depth = 0;
    bool directory = false;
    bool expanded = false;
    std::string note;
    /// El nivel de la ruta, en la lista de los que no caben en la barra; -1 en lo demás.
    int level = -1;
};

/// Lo que cuelga de una carpeta, con su propio desplegado: no mueve el de la barra lateral.
class PathBranch {
public:
    virtual ~PathBranch() = default;
    virtual std::vector<PathRow> rows() const = 0;
    virtual void toggle(const std::string &path) = 0;
    std::function<void()> onChange;

    static std::unique_ptr<PathBranch> local(const std::string &folder);
    static std::unique_ptr<PathBranch> remote(const editor::remote::Tree &source, const std::string &folder);
};

/// `origen › carpeta › … › archivo`, encima del código, y el panel con el contenido del nivel pulsado.
class PathBar final : public cutefish::ui::View {
public:
    static constexpr double kHeight = 26;
    /// El índice del `…`, que agrupa las carpetas que no caben.
    static constexpr std::size_t kMore = static_cast<std::size_t>(-1);

    PathBar();
    ~PathBar() override;

    /// Sin archivo guardado no hay ruta que mostrar.
    void setTrail(std::optional<PathTrail> trail);
    const std::optional<PathTrail> &trail() const { return m_trail; }
    void closeFolder();

    std::function<std::unique_ptr<PathBranch>(const PathSegment &segment)> branch;
    std::function<void(const std::string &file)> onOpen;
    /// Para lo que no puede hacerse dentro del suceso que lo pide, como destruir el panel desde su propio clic.
    std::function<void(std::function<void()>)> defer;

    cutefish::ui::SizeF sizeHint() const override { return {0, kHeight}; }

protected:
    void layout() override;
    void paint(cutefish::ui::Painter &painter) override;
    bool acceptsPointer() const override { return true; }
    void pointerRelease(const cutefish::ui::PointerEvent &event) override;

private:
    struct Segment {
        cutefish::ui::Icon *icon;
        cutefish::ui::Label *label;
        cutefish::ui::Label *chevron;
        cutefish::ui::RectF area;
    };
    class Panel;

    void showFolder(std::size_t index);
    void setBranch(std::unique_ptr<PathBranch> branch);
    void reloadPanel();

    std::optional<PathTrail> m_trail;
    std::vector<Segment> m_segments;
    std::unique_ptr<cutefish::ui::Window> m_popup;
    std::unique_ptr<PathBranch> m_branch;
    Panel *m_panel = nullptr;
    std::size_t m_open = 0;
    cutefish::ui::Label *m_more = nullptr;
    cutefish::ui::Label *m_moreChevron = nullptr;
    cutefish::ui::RectF m_moreArea;
    /// Los niveles de 1 a este, sin incluirlo, están agrupados en `…`.
    std::size_t m_first = 1;
    cutefish::ui::PointF m_anchor;
    double m_width = 0;
};
