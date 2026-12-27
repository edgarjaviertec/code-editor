#include "PathBar.h"

#include "EditorTheme.h"
#include "base/thread_pool.h"
#include "editor/RemoteTree.hpp"
#include "editor/Workspace.hpp"
#include "ui/bubble_shape.h"
#include "ui/event.h"
#include "ui/icon.h"
#include "ui/keys.h"
#include "ui/label.h"
#include "ui/painter.h"
#include "ui/path.h"
#include "ui/scroll_view.h"
#include "ui/theme.h"
#include "ui/window.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <libintl.h>
#include <map>
#include <utility>

namespace ui = cutefish::ui;
namespace fs = std::filesystem;

namespace {

const char *tr(const char *text)
{
    return gettext(text);
}

// Las mismas medidas que en Mac.
constexpr double kSide = 12;
constexpr double kChevronGap = 9;
constexpr double kChevron = 6;
constexpr double kIcon = 16;
constexpr double kTextGap = 5;
constexpr double kRowHeight = 24;
// Los niveles van abajo: con el margen que el código deja encima quedan 8 a la vista a cada lado.
constexpr double kLevelTop = 6;
constexpr double kLevelHeight = 18;
constexpr double kPanelWidth = 275;
constexpr double kPanelHeight = 320;
constexpr double kPadding = 11;
constexpr double kRadius = 10;

void registerHomeGlyph()
{
    static bool done = false;
    if (std::exchange(done, true))
        return;
    ui::Icon::registerGlyph("editor-home",
        R"(<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16" viewBox="0 0 16 16" fill="none"><path d="M2 7.5 8 2.2l6 5.3M3.5 6.5V13.5h9V6.5M6.5 13.5v-4h3v4" stroke="currentColor" stroke-linejoin="round" stroke-linecap="round"/></svg>)");
}

std::string joined(const std::string &folder, const std::string &name)
{
    return !folder.empty() && folder.back() == '/' ? folder + name : folder + "/" + name;
}

std::vector<std::string> parts(const std::string &path)
{
    std::vector<std::string> result;
    for (const fs::path &part : fs::path(path).relative_path()) {
        if (!part.empty())
            result.push_back(part.string());
    }
    return result;
}

/// Añade a `trail` los niveles de `names` por debajo de `folder`; el último es el archivo.
void descend(PathTrail &trail, std::string folder, const std::vector<std::string> &names)
{
    for (std::size_t i = 0; i < names.size(); ++i) {
        folder = joined(folder, names[i]);
        const bool last = i + 1 == names.size();
        trail.segments.push_back({names[i], last ? "editor-file" : "folder", last ? std::string() : folder});
    }
}

/// Una carpeta de este equipo, leída como las de la barra lateral.
class LocalBranch final : public PathBranch {
public:
    explicit LocalBranch(const std::string &folder)
    {
        std::error_code error;
        m_root = m_workspace.addRoot(folder, error);
        if (m_root != 0)
            expand(m_root);
    }

    ~LocalBranch() override
    {
        for (auto &[id, load] : m_loads)
            load.cancel->store(true);
    }

    std::vector<PathRow> rows() const override
    {
        std::vector<PathRow> result;
        for (const editor::TreeRow &row : m_workspace.rows()) {
            const std::string path = row.path.string();
            if (row.depth > 0)
                result.push_back({path, row.path.filename().string(), row.depth - 1, row.directory, row.expanded, {}});
            if (row.error)
                result.push_back({path, {}, row.depth, false, false, row.error.message()});
            else if (row.expanded && row.empty)
                result.push_back({path, {}, row.depth, false, false, tr("Empty")});
        }
        return result;
    }

    void toggle(const std::string &path) override
    {
        for (const editor::TreeRow &row : m_workspace.rows()) {
            if (row.path.string() != path)
                continue;
            const editor::NodeId id = row.id;
            if (row.expanded && !row.error) {
                m_workspace.collapse(id);
                changed();
            } else {
                expand(id);
            }
            return;
        }
    }

private:
    struct Load {
        cutefish::base::Job job;
        std::shared_ptr<std::atomic_bool> cancel;
    };

    void changed()
    {
        if (onChange)
            onChange();
    }

    void expand(editor::NodeId id)
    {
        const std::uint64_t generation = m_workspace.expand(id);
        changed();
        const auto found = std::find_if(m_workspace.rows().begin(), m_workspace.rows().end(),
                                        [id](const editor::TreeRow &row) { return row.id == id; });
        if (generation == 0 || found == m_workspace.rows().end())
            return;
        auto cancel = std::make_shared<std::atomic_bool>(false);
        Load &load = m_loads[id];
        load.cancel = cancel;
        load.job = cutefish::base::runInThread(
            [path = found->path, cancel] { return editor::Workspace::readChildren(path, *cancel); },
            [this, id, generation](editor::Listing listing) {
                if (m_workspace.accept(id, generation, std::move(listing)))
                    changed();
            });
    }

    editor::Workspace m_workspace;
    editor::NodeId m_root = 0;
    std::map<editor::NodeId, Load> m_loads;
};

/// Una carpeta del servidor, sobre la misma conexión que la barra lateral.
class RemoteBranch final : public PathBranch {
public:
    RemoteBranch(const editor::remote::Tree &source, const std::string &folder)
        : m_tree(source.branch(folder))
    {
        if (!m_tree->listed(folder))
            load(folder);
    }

    std::vector<PathRow> rows() const override
    {
        using Kind = editor::remote::TreeRow::Kind;
        std::vector<PathRow> result;
        const std::vector<editor::remote::TreeRow> rows = m_tree->rows();
        for (std::size_t i = 1; i < rows.size(); ++i) {
            const editor::remote::TreeRow &row = rows[i];
            const std::string note = row.kind == Kind::Loading ? std::string(tr("Loading…"))
                : row.kind == Kind::Empty ? std::string(tr("Empty")) : std::string();
            result.push_back({row.path, row.name, row.depth - 1, row.kind == Kind::Directory, row.expanded, note});
        }
        // La carpeta del panel aún no se ha leído: su árbol solo trae la fila raíz.
        if (result.empty())
            result.push_back({m_tree->root(), {}, 0, false, false,
                              m_failed ? tr("Could not open the folder") : tr("Loading…")});
        return result;
    }

    void toggle(const std::string &path) override
    {
        m_failed = false;
        if (m_tree->toggle(path))
            load(path);
        else if (onChange)
            onChange();
    }

private:
    void load(const std::string &folder)
    {
        auto load = std::make_shared<editor::remote::TreeLoad>(*m_tree, folder);
        m_loads[folder] = cutefish::base::runInThread(
            [load] { return load->run(); },
            [this, load](editor::remote::Status status) {
                load->apply(*m_tree);
                m_failed = !status && status.error != editor::remote::Error::Cancelled;
                if (onChange)
                    onChange();
            });
        if (onChange)
            onChange();
    }

    std::unique_ptr<editor::remote::Tree> m_tree;
    std::map<std::string, cutefish::base::Job> m_loads;
    bool m_failed = false;
};

/// Los niveles agrupados en `…`. Al elegir uno, el panel pasa a mostrar su carpeta.
class LevelsBranch final : public PathBranch {
public:
    LevelsBranch(const PathTrail &trail, std::size_t end)
    {
        for (std::size_t i = 1; i < end; ++i) {
            const PathSegment &part = trail.segments[i];
            m_rows.push_back({part.folder, part.title, 0, true, false, {}, static_cast<int>(i)});
        }
    }

    std::vector<PathRow> rows() const override { return m_rows; }
    void toggle(const std::string &) override {}

private:
    std::vector<PathRow> m_rows;
};

/// Las filas del panel, tan alto como todas juntas: quien las desplaza es su ScrollView.
class PathList final : public ui::View {
public:
    PathList() { setName("editor:pathList"); }

    std::function<void(const PathRow &)> onClick;

    void setRows(std::vector<PathRow> rows, const std::string &current)
    {
        for (const Cells &cells : m_cells) {
            for (ui::View *view : {static_cast<ui::View *>(cells.chevron), static_cast<ui::View *>(cells.icon),
                                   static_cast<ui::View *>(cells.label)})
                takeChild(view);
        }
        m_cells.clear();
        m_rows = std::move(rows);
        m_current = current;
        m_hovered.reset();
        const ui::Theme &theme = ui::Theme::current();
        for (const PathRow &row : m_rows) {
            Cells cells{addChild<ui::Icon>(row.expanded ? "chevron-down" : "chevron-right", 12),
                        addChild<ui::Icon>(row.directory ? "folder" : "editor-file", 16),
                        addChild<ui::Label>(row.note.empty() ? row.name : row.note)};
            cells.chevron->setVisible(row.directory && row.level < 0);
            cells.chevron->setColor(theme.disabledText);
            cells.icon->setVisible(row.note.empty());
            cells.label->setFontSize(12);
            cells.label->setElide(ui::Label::Elide::Middle);
            if (!row.note.empty())
                cells.label->setColor(theme.disabledText);
            m_cells.push_back(cells);
        }
        requestLayout();
        requestPaint();
    }

    double height() const { return m_rows.size() * kRowHeight; }
    ui::SizeF sizeHint() const override { return {0, height()}; }

protected:
    void layout() override
    {
        for (std::size_t i = 0; i < m_rows.size(); ++i) {
            const double y = i * kRowHeight;
            double x = 10 + m_rows[i].depth * 14;
            m_cells[i].chevron->setGeometry({x, y + (kRowHeight - 12) / 2, 12, 12});
            if (m_rows[i].level < 0)
                x += 18;
            if (m_rows[i].note.empty()) {
                m_cells[i].icon->setGeometry({x, y + (kRowHeight - kIcon) / 2, kIcon, kIcon});
                x += 22;
            } else {
                x += 1;
            }
            const double text = m_cells[i].label->sizeHint().height;
            m_cells[i].label->setGeometry(
                {x, y + std::round((kRowHeight - text) / 2), std::max(0.0, geometry().width - x - 8), text});
        }
    }

    void paint(ui::Painter &painter) override
    {
        const ui::Theme &theme = ui::Theme::current();
        for (std::size_t i = 0; i < m_rows.size(); ++i) {
            const bool marked = m_rows[i].note.empty() && m_rows[i].path == m_current;
            if (!marked && m_hovered != i)
                continue;
            painter.drawRoundedRect({4, i * kRowHeight + 1, std::max(0.0, geometry().width - 8), kRowHeight - 2},
                                    {theme.mediumRadius, 0, ui::Corners::Circular},
                                    theme.text.withAlpha(marked ? 0.1 : 0.05));
        }
    }

    bool acceptsPointer() const override { return true; }
    void pointerMove(const ui::PointerEvent &event) override { hover(event.position.y); }
    void hoverMove(const ui::PointerEvent &event) override { hover(event.position.y); }
    void pointerLeave() override
    {
        m_hovered.reset();
        requestPaint();
    }

    void pointerRelease(const ui::PointerEvent &event) override
    {
        const std::optional<std::size_t> index = at(event.position.y);
        if (event.button == ui::MouseButton::Left && index && onClick)
            onClick(m_rows[*index]);
    }

private:
    struct Cells {
        ui::Icon *chevron;
        ui::Icon *icon;
        ui::Label *label;
    };

    std::optional<std::size_t> at(double y) const
    {
        if (y < 0 || y >= height())
            return std::nullopt;
        const auto index = static_cast<std::size_t>(y / kRowHeight);
        return m_rows[index].note.empty() ? std::optional(index) : std::nullopt;
    }

    void hover(double y)
    {
        const std::optional<std::size_t> index = at(y);
        if (index == m_hovered)
            return;
        m_hovered = index;
        requestPaint();
    }

    std::vector<PathRow> m_rows;
    std::vector<Cells> m_cells;
    std::string m_current;
    std::optional<std::size_t> m_hovered;
};

ui::BubbleShape panelShape(ui::SizeF size)
{
    ui::BubbleShape shape;
    shape.width = size.width - 1;
    shape.height = size.height - 1;
    shape.radius = kRadius;
    shape.continuousCorners = false;
    return shape;
}

/// Centrado bajo su nivel y libre de salir de la ventana; si no cabe en la pantalla, el compositor lo abre
/// sobre la barra o lo corre. La app no se entera de dónde acaba: por eso el panel no lleva flecha.
ui::PopupPlacement underLevel(ui::PointF bar)
{
    ui::PopupPlacement placement;
    // El rectángulo abarca el alto de la barra: al abrirse hacia arriba no la tapa.
    placement.anchorRect = {bar.x, bar.y, 1, PathBar::kHeight};
    placement.anchor = ui::PopupAnchor::Bottom;
    placement.gravity = ui::PopupAnchor::Bottom;
    placement.flipX = false;
    return placement;
}

}

/// El fondo con borde que envuelve la lista.
class PathBar::Panel final : public ui::View {
public:
    Panel()
    {
        m_scroll = addChild<ui::ScrollView>();
        m_scroll->setScrollDirections(false, true);
        list = m_scroll->setContent<PathList>();
        list->setLayoutHints({.fillWidth = true});
    }

    void scrollToTop() { m_scroll->setScrollPosition({0, 0}); }

    PathList *list;
    std::function<void()> onEscape;

protected:
    void layout() override
    {
        m_scroll->setGeometry({1, kPadding, std::max(0.0, geometry().width - 2),
                               std::max(0.0, geometry().height - 2 * kPadding)});
    }

    void paint(ui::Painter &painter) override
    {
        const bool dark = ui::Theme::current().darkMode;
        const ui::Path path = panelShape(geometry().size()).path();
        painter.save();
        painter.translate({0.5, 0.5});
        painter.fillPath(path, ui::Color::rgb(dark ? 0x2E2E31 : 0xF6F6F7));
        painter.strokePath(path, ui::Theme::current().text.withAlpha(0.28), 1);
        painter.restore();
    }

    bool acceptsFocus() const override { return true; }
    bool keyPress(const ui::KeyEvent &event) override
    {
        if (event.key != ui::key::Escape || !onEscape)
            return false;
        onEscape();
        return true;
    }

private:
    ui::ScrollView *m_scroll;
};

PathTrail PathTrail::local(const std::string &file)
{
    std::error_code error;
    const char *variable = std::getenv("HOME");
    // Las dos, sin enlaces: si no, una dentro de la otra no se reconoce.
    const std::string path = fs::weakly_canonical(file, error).string();
    const std::string home = variable ? fs::weakly_canonical(variable, error).string() : std::string();
    PathTrail trail;
    trail.file = path;
    if (!home.empty() && path.starts_with(home + "/")) {
        trail.segments.push_back({fs::path(home).filename().string(), "editor-home", home});
        descend(trail, home, parts(path.substr(home.size())));
    } else {
        descend(trail, "/", parts(path));
    }
    return trail;
}

PathTrail PathTrail::remote(const std::string &file, const std::string &profile, const std::string &server,
                            const std::string &root)
{
    PathTrail trail;
    trail.file = file;
    trail.profile = profile;
    trail.segments.push_back({server, "editor-server", root.empty() ? "/" : root});
    if (!root.empty() && root != "/" && file.starts_with(root + "/")) {
        trail.segments.push_back({fs::path(root).filename().string(), "folder", root});
        descend(trail, root, parts(file.substr(root.size())));
    } else {
        descend(trail, "/", parts(file));
    }
    return trail;
}

std::unique_ptr<PathBranch> PathBranch::local(const std::string &folder)
{
    return std::make_unique<LocalBranch>(folder);
}

std::unique_ptr<PathBranch> PathBranch::remote(const editor::remote::Tree &source, const std::string &folder)
{
    return std::make_unique<RemoteBranch>(source, folder);
}

PathBar::PathBar()
{
    registerHomeGlyph();
    setName("editor:pathBar");
    m_more = addChild<ui::Label>("…");
    m_more->setFontSize(12);
    m_more->setVisible(false);
    m_moreChevron = addChild<ui::Label>("›");
    m_moreChevron->setFontSize(12);
    m_moreChevron->setColor(ui::Theme::current().disabledText);
    m_moreChevron->setVisible(false);
}

PathBar::~PathBar()
{
    closeFolder();
}

void PathBar::setTrail(std::optional<PathTrail> trail)
{
    setVisible(trail.has_value());
    if (trail == m_trail)
        return;
    closeFolder();
    for (const Segment &segment : m_segments) {
        takeChild(segment.icon);
        takeChild(segment.label);
        takeChild(segment.chevron);
    }
    m_segments.clear();
    m_trail = std::move(trail);
    if (m_trail) {
        for (const PathSegment &part : m_trail->segments) {
            Segment segment{addChild<ui::Icon>(part.icon, 14), addChild<ui::Label>(part.title),
                            addChild<ui::Label>("›"), {}};
            segment.label->setFontSize(12);
            segment.label->setElide(ui::Label::Elide::Middle);
            segment.chevron->setFontSize(12);
            segment.chevron->setColor(ui::Theme::current().disabledText);
            m_segments.push_back(segment);
        }
    }
    requestLayout();
    requestPaint();
}

void PathBar::layout()
{
    // Con otro ancho, el panel ya no quedaría bajo su nivel.
    if (m_width != geometry().width && m_popup && defer)
        defer([this] { closeFolder(); });
    m_width = geometry().width;
    constexpr double between = 2 * kChevronGap + kChevron;
    std::vector<double> widths;
    double total = m_segments.empty() ? 0 : (m_segments.size() - 1) * between;
    for (const Segment &segment : m_segments) {
        // Sin holgura, Label recorta el texto con puntos suspensivos.
        widths.push_back(kIcon + kTextGap + std::ceil(segment.label->sizeHint().width) + 2);
        total += widths.back();
    }
    // Sin sitio, quedan el origen, el archivo y las carpetas más cercanas a este; el resto va en `…`.
    const std::size_t count = widths.size();
    const double room = geometry().width - 2 * kSide;
    const double more = std::ceil(m_more->sizeHint().width) + 2;
    m_first = 1;
    if (count > 2 && total > room) {
        double used = widths.front() + more + widths.back() + 2 * between;
        m_first = count - 1;
        while (m_first > 2 && used + widths[m_first - 1] + between <= room) {
            --m_first;
            used += widths[m_first] + between;
        }
    }
    const bool grouped = m_first > 1;
    m_more->setVisible(grouped);
    m_moreChevron->setVisible(grouped);
    m_moreArea = {};

    double x = kSide;
    for (std::size_t i = 0; i < m_segments.size(); ++i) {
        Segment &segment = m_segments[i];
        const double text = segment.label->sizeHint().height;
        const double top = std::round(kLevelTop + (kLevelHeight - text) / 2);
        const bool hidden = i >= 1 && i < m_first;
        segment.icon->setVisible(!hidden);
        segment.label->setVisible(!hidden);
        segment.chevron->setVisible(!hidden && i > 0);
        if (hidden) {
            segment.area = {};
            continue;
        }
        if (grouped && i == m_first) {
            m_moreChevron->setGeometry({x + kChevronGap, top, kChevron + 2, text});
            x += between;
            m_more->setGeometry({x, top, more, text});
            m_moreArea = {x - 5, kLevelTop, more + 10, kLevelHeight};
            x += more;
        }
        if (i > 0) {
            segment.chevron->setGeometry({x + kChevronGap, top, kChevron + 2, text});
            x += between;
        }
        const double width = std::max(kIcon, std::min(widths[i], geometry().width - kSide - x));
        segment.icon->setGeometry({x + 1, kLevelTop + (kLevelHeight - 14) / 2, 14, 14});
        segment.label->setGeometry({x + kIcon + kTextGap, top, std::max(0.0, width - kIcon - kTextGap), text});
        segment.area = {x - 5, kLevelTop, width + 10, kLevelHeight};
        x += width;
    }
}

void PathBar::paint(ui::Painter &painter)
{
    const ui::Theme &theme = ui::Theme::current();
    painter.fillRect({0, 0, geometry().width, geometry().height}, EditorTheme::current().background);
    if (m_popup && (m_open == kMore || m_open < m_segments.size()))
        painter.drawRoundedRect(m_open == kMore ? m_moreArea : m_segments[m_open].area,
                                {5, 0, ui::Corners::Circular}, theme.text.withAlpha(0.09));
}

void PathBar::pointerRelease(const ui::PointerEvent &event)
{
    if (event.button != ui::MouseButton::Left || !m_trail)
        return;
    const auto hit = [&event](const ui::RectF &area) {
        return event.position.x >= area.x && event.position.x < area.x + area.width;
    };
    std::optional<std::size_t> index;
    if (hit(m_moreArea))
        index = kMore;
    for (std::size_t i = 0; i < m_segments.size() && !index; ++i) {
        if (hit(m_segments[i].area))
            index = i;
    }
    if (!index)
        return;
    if (m_popup && m_open == *index)
        closeFolder();
    else
        showFolder(*index);
}

void PathBar::showFolder(std::size_t index)
{
    closeFolder();
    if (!window())
        return;
    std::unique_ptr<PathBranch> found;
    if (index == kMore)
        found = std::make_unique<LevelsBranch>(*m_trail, m_first);
    // El del archivo no hace nada.
    else if (!m_trail->segments[index].folder.empty() && branch)
        found = branch(m_trail->segments[index]);
    if (!found)
        return;
    m_open = index;
    const ui::RectF &area = index == kMore ? m_moreArea : m_segments[index].area;
    const ui::PointF bar = mapToWindow({0, 0});
    m_anchor = {std::round(bar.x + area.x + area.width / 2), bar.y};

    auto panel = std::make_unique<Panel>();
    m_panel = panel.get();
    m_panel->onEscape = [this] { defer([this] { closeFolder(); }); };
    m_panel->list->onClick = [this](const PathRow &row) {
        defer([this, row] {
            if (!m_branch)
                return;
            if (row.level >= 0) {
                if (auto next = branch(m_trail->segments[row.level])) {
                    m_panel->scrollToTop();
                    setBranch(std::move(next));
                }
            } else if (row.directory) {
                m_branch->toggle(row.path);
            } else {
                closeFolder();
                if (onOpen)
                    onOpen(row.path);
            }
        });
    };

    m_popup = ui::Window::createPopup(window(), underLevel(m_anchor));
    m_popup->setBackgroundColor(ui::Color{0, 0, 0, 0});
    m_popup->onCloseRequested = [this] { defer([this] { closeFolder(); }); };
    m_popup->setContentView(std::move(panel));
    setBranch(std::move(found));
    m_popup->show();
    m_panel->setFocus();
    requestPaint();
}

void PathBar::setBranch(std::unique_ptr<PathBranch> next)
{
    m_branch = std::move(next);
    m_branch->onChange = [this] { reloadPanel(); };
    reloadPanel();
}

void PathBar::reloadPanel()
{
    if (!m_popup || !m_branch)
        return;
    m_panel->list->setRows(m_branch->rows(), m_trail->file);
    const double body = std::min(m_panel->list->height() + 2 * kPadding, kPanelHeight);
    const ui::SizeF size{kPanelWidth, body};
    m_popup->resize(size);
    const ui::PopupPlacement placement = underLevel(m_anchor);
    // Una ventana flotante a la vista solo cambia de tamaño al volver a colocarla.
    m_popup->setPopupPlacement(placement);
    m_popup->setBodyShape(panelShape(size).path());
}

void PathBar::closeFolder()
{
    m_panel = nullptr;
    m_branch.reset();
    if (m_popup) {
        m_popup->hide();
        m_popup.reset();
        requestPaint();
    }
}
