#include "ProjectSidebar.h"

#include "ui/button.h"
#include "ui/color_provider.h"
#include "ui/event.h"
#include "ui/label.h"
#include "ui/list_view.h"
#include "ui/menu.h"
#include "ui/painter.h"
#include "ui/theme.h"

#include <algorithm>
#include <utility>

namespace ui = cutefish::ui;

/// Una fila reciclable: se vuelve a enlazar con otro nodo al desplazar.
class ProjectSidebar::Row : public ui::View {
public:
    explicit Row(ProjectSidebar &sidebar)
        : m_sidebar(sidebar)
    {
        setName("editor:projectRow");
        m_label = addChild<ui::Label>();
        m_label->setElide(ui::Label::Elide::Middle);
    }

    void bind(const editor::TreeRow &row)
    {
        m_id = row.id;
        m_depth = row.depth;
        const std::string marker = !row.directory ? "    " : row.expanded ? "▾ " : "▸ ";
        m_label->setText(marker + row.path.filename().string() + (row.error ? "  ⚠" : ""));
        setToolTip(row.error ? row.error.message() : row.path.string());
        place();
        requestPaint();
    }

    bool acceptsPointer() const override { return true; }

protected:
    void layout() override { place(); }

    void paint(ui::Painter &painter) override
    {
        if (!m_hovered)
            return;
        ui::Color color = ui::Theme::current().text;
        color.a = 24;
        painter.fillRect(localRect(), color);
    }

    void pointerEnter() override
    {
        m_hovered = true;
        requestPaint();
    }

    void pointerLeave() override
    {
        m_hovered = false;
        requestPaint();
    }

    void pointerPress(const ui::PointerEvent &event) override
    {
        if (event.button == ui::MouseButton::Right)
            m_sidebar.showMenu(m_id, *this, event.position);
    }

    void pointerRelease(const ui::PointerEvent &event) override
    {
        const bool inside = event.position.x >= 0 && event.position.y >= 0
            && event.position.x < geometry().width && event.position.y < geometry().height;
        if (event.button == ui::MouseButton::Left && inside)
            m_sidebar.activate(m_id);
    }

private:
    void place()
    {
        const double left = 8 + m_depth * 14;
        const double height = m_label->sizeHint().height;
        m_label->setGeometry({left, (geometry().height - height) / 2,
                              std::max(0.0, geometry().width - left - 8), height});
    }

    ProjectSidebar &m_sidebar;
    ui::Label *m_label;
    editor::NodeId m_id = 0;
    int m_depth = 0;
    bool m_hovered = false;
};

ProjectSidebar::ProjectSidebar(editor::Workspace &workspace)
    : m_workspace(workspace)
{
    setName("editor:sidebar");
    m_add = addChild<ui::Button>("Agregar carpeta…");
    m_add->setName("editor:addFolder");
    m_add->onClicked = [this] {
        if (onAddFolder)
            onAddFolder();
    };
    m_list = addChild<ui::ListView>();
    m_list->setName("editor:projectList");
    m_list->setRowHeight(26);
    m_list->createItem = [this]() -> std::unique_ptr<ui::View> { return std::make_unique<Row>(*this); };
    m_list->bindItem = [this](ui::View *item, std::size_t index) {
        if (index < m_workspace.rows().size())
            static_cast<Row *>(item)->bind(m_workspace.rows()[index]);
    };
}

ProjectSidebar::~ProjectSidebar()
{
    for (auto &[id, load] : m_loads)
        load.cancel->store(true);
}

void ProjectSidebar::layout()
{
    const double width = geometry().width;
    const double height = geometry().height;
    const double button = m_add->sizeHint().height;
    m_add->setGeometry({6, 6, std::max(0.0, width - 12), button});
    // El último píxel queda para el borde.
    m_list->setGeometry({0, button + 12, std::max(0.0, width - 1), std::max(0.0, height - button - 12)});
}

// Fondo y borde propios para que no se confunda con el editor.
void ProjectSidebar::paint(ui::Painter &painter)
{
    painter.fillRect(localRect(), ui::Theme::current().secondBackground);
    painter.fillRect({geometry().width - 1, 0, 1, geometry().height}, ui::color(ui::ColorId::HeaderSeparator));
}

const editor::TreeRow *ProjectSidebar::row(editor::NodeId id) const
{
    const auto &rows = m_workspace.rows();
    const auto found = std::find_if(rows.begin(), rows.end(), [id](const auto &row) { return row.id == id; });
    return found == rows.end() ? nullptr : &*found;
}

void ProjectSidebar::activate(editor::NodeId id)
{
    const editor::TreeRow *found = row(id);
    if (!found)
        return;
    if (!found->directory) {
        if (onOpenFile)
            onOpenFile(found->path.string());
        return;
    }
    // Activar una carpeta que falló reintenta la lectura.
    if (found->expanded && !found->error) {
        cancelLoad(id);
        m_workspace.collapse(id);
        refreshRows();
    } else {
        expand(id);
    }
}

void ProjectSidebar::expand(editor::NodeId id)
{
    const std::uint64_t generation = m_workspace.expand(id);
    refreshRows();
    const editor::TreeRow *found = row(id);
    if (generation == 0 || !found)
        return;
    cancelLoad(id);
    auto cancel = std::make_shared<std::atomic_bool>(false);
    Load &load = m_loads[id];
    load.cancel = cancel;
    load.job = cutefish::base::runInThread(
        [path = found->path, cancel] { return editor::Workspace::readChildren(path, *cancel); },
        [this, id, generation](editor::Listing listing) {
            m_loads.erase(id);
            if (m_workspace.accept(id, generation, std::move(listing)))
                refreshRows();
        });
}

void ProjectSidebar::cancelLoad(editor::NodeId id)
{
    const auto found = m_loads.find(id);
    if (found == m_loads.end())
        return;
    found->second.cancel->store(true);
    m_loads.erase(found);
}

void ProjectSidebar::addRoot(const std::string &path)
{
    std::error_code ec;
    if (m_workspace.addRoot(path, ec) == 0) {
        if (onError)
            onError(ec.message());
        return;
    }
    refreshRows();
}

void ProjectSidebar::refreshFolder(editor::NodeId id)
{
    const editor::TreeRow *found = row(id);
    if (!found)
        return;
    const bool expanded = found->expanded;
    cancelLoad(id);
    m_workspace.refresh(id);
    if (expanded)
        expand(id);
    else
        refreshRows();
}

void ProjectSidebar::removeRoot(editor::NodeId id)
{
    if (!m_workspace.removeRoot(id))
        return;
    for (auto load = m_loads.begin(); load != m_loads.end();) {
        if (m_workspace.contains(load->first)) {
            ++load;
        } else {
            load->second.cancel->store(true);
            load = m_loads.erase(load);
        }
    }
    refreshRows();
}

void ProjectSidebar::refreshRows()
{
    m_list->setRowCount(m_workspace.rows().size());
    m_list->reload();
}

void ProjectSidebar::showMenu(editor::NodeId id, ui::View &source, ui::PointF position)
{
    const editor::TreeRow *found = row(id);
    if (!found || !found->directory || !window())
        return;
    m_menu = std::make_unique<ui::Menu>();
    m_menu->addItem("Actualizar", [this, id] { refreshFolder(id); });
    if (found->depth == 0)
        m_menu->addItem("Quitar del proyecto", [this, id] { removeRoot(id); });
    m_menu->popup(window(), source.mapToWindow(position));
}
