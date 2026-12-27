#include "ProjectSidebar.h"
#include "SearchArea.h"
#include "ServersDialog.h"

#include "base/i18n.h"
#include "base/url.h"
#include "ui/color_provider.h"
#include "ui/drag.h"
#include "ui/event.h"
#include "ui/icon.h"
#include "ui/label.h"
#include "ui/list_view.h"
#include "ui/menu.h"
#include "ui/painter.h"
#include "ui/theme.h"
#include "ui/window.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace i18n = cutefish::i18n;
using i18n::tr;

namespace ui = cutefish::ui;

namespace {

// Margen lateral y alto de fila de la barra del gestor de archivos de Cutefish.
constexpr double kInset = 9;
constexpr double kRowHeight = 32;
// Deja libre la línea de los botones de la ventana.
constexpr double kTop = 40;
// Ancho pulsable de la «×», a la izquierda de cada archivo abierto.
constexpr double kCloseWidth = 24;

const char *fileGlyph = "editor-file";
// Ancho pulsable del botón de expulsar.
constexpr double kEjectWidth = 24;
constexpr const char *kUriList = "text/uri-list";
/// Lo que hay que mover el ratón para que un clic pase a ser arrastre.
constexpr double kDragDistance = 8;

void registerGlyphs()
{
    static bool done = false;
    if (std::exchange(done, true))
        return;
    ui::Icon::registerGlyph(fileGlyph,
        R"(<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16" viewBox="0 0 16 16" fill="none"><path d="M4 1.5h5L12.5 5v8.5a1 1 0 0 1-1 1h-7a1 1 0 0 1-1-1v-11a1 1 0 0 1 .5-1zM9 1.5V5h3.5" stroke="currentColor" stroke-linejoin="round"/></svg>)");
    ui::Icon::registerGlyph("editor-eject",
        R"(<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16" viewBox="0 0 16 16" fill="currentColor"><path d="M8 2.5 13.5 9h-11zM2.5 11h11v2.5h-11z"/></svg>)");
    ui::Icon::registerGlyph("editor-cloud",
        R"(<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16" viewBox="0 0 16 16" fill="none"><path d="M5 12.5H4.3a3.1 3.1 0 0 1-.4-6.2 4.3 4.3 0 0 1 8.4-.4 3.3 3.3 0 0 1-.4 6.6H11M8 14V8M5.7 10.2 8 7.9l2.3 2.3" stroke="currentColor" stroke-width="1.4" stroke-linecap="round" stroke-linejoin="round"/></svg>)");
    registerServerGlyphs();
}

}

/// Una fila reciclable: título de sección, archivo abierto o nodo del árbol.
namespace {

/// Las filas de espera y de carpeta vacía son avisos: ni se pulsan ni se marcan.
bool isItem(const editor::remote::TreeRow &row)
{
    using Kind = editor::remote::TreeRow::Kind;
    return row.kind == Kind::File || row.kind == Kind::Directory;
}

}

class ProjectSidebar::Row : public ui::View {
public:
    explicit Row(ProjectSidebar &sidebar)
        : m_sidebar(sidebar)
    {
        setName("editor:projectRow");
        m_lead = addChild<ui::Icon>("", 12);
        m_icon = addChild<ui::Icon>("", 16);
        m_label = addChild<ui::Label>();
        m_label->setElide(ui::Label::Elide::Middle);
        m_eject = addChild<ui::Icon>("editor-eject", 12);
        m_spinner = addChild<Spinner>();
    }

    void bind(const Entry &entry)
    {
        m_entry = entry;
        std::string text;
        std::string tip;
        if (entry.kind == Entry::Kind::Section) {
            text = entry.title;
        } else if (entry.kind == Entry::Kind::Document) {
            const OpenDocument &document = m_sidebar.m_documents[entry.index];
            text = tip = document.title;
        } else if (stale()) {
            return;
        } else if (entry.kind == Entry::Kind::Empty) {
            text = tr("Empty");
        } else if (entry.kind == Entry::Kind::Server) {
            text = m_sidebar.m_remoteName;
        } else if (entry.kind == Entry::Kind::Connecting) {
            text = tr("Connecting…");
        } else if (entry.kind == Entry::Kind::Remote) {
            const editor::remote::TreeRow &row = m_sidebar.m_remoteRows[entry.index];
            const bool waiting = row.kind == editor::remote::TreeRow::Kind::Loading;
            const bool nothing = row.kind == editor::remote::TreeRow::Kind::Empty;
            text = waiting ? std::string(tr("Loading…")) : nothing ? std::string(tr("Empty")) : row.name;
            tip = waiting || nothing ? std::string() : row.path;
        } else {
            const editor::TreeRow &row = m_sidebar.m_workspace.rows()[entry.index];
            text = row.path.filename().string() + (row.error ? "  ⚠" : "");
            tip = row.error ? row.error.message() : row.path.string();
        }
        m_label->setText(text);
        setToolTip(tip);
        place();
        requestPaint();
    }

    bool acceptsPointer() const override
    {
        if (m_entry.kind == Entry::Kind::Document && !stale() && m_sidebar.m_documents[m_entry.index].loading)
            return false;
        if (m_entry.kind == Entry::Kind::Remote && !stale())
            return isItem(m_sidebar.m_remoteRows[m_entry.index]);
        return m_entry.kind != Entry::Kind::Section && m_entry.kind != Entry::Kind::Connecting
            && m_entry.kind != Entry::Kind::Empty;
    }

    /// Una fila reciclable puede sobrevivir un instante a la lista que enlazó: al mover la última pestaña de la
    /// ventana a otra, la lista se vacía antes de volver a enlazar las filas, y el diseño de la ventana pasa entre
    /// medias. Con un índice que ya no existe no hay nada que dibujar ni activar.
    bool stale() const
    {
        if (m_entry.kind == Entry::Kind::Document)
            return m_entry.index >= m_sidebar.m_documents.size();
        if (m_entry.kind == Entry::Kind::Node || (m_entry.kind == Entry::Kind::Empty && m_entry.local))
            return m_entry.index >= m_sidebar.m_workspace.rows().size();
        if (m_entry.kind == Entry::Kind::Empty)
            return !m_sidebar.m_remote;
        if (m_entry.kind == Entry::Kind::Remote)
            return !m_sidebar.m_remote || m_entry.index >= m_sidebar.m_remoteRows.size();
        if (m_entry.kind == Entry::Kind::Server || m_entry.kind == Entry::Kind::Connecting)
            return !m_sidebar.m_remote;
        return false;
    }

protected:
    void layout() override { place(); }

    void paint(ui::Painter &painter) override
    {
        if (stale())
            return;
        const ui::Theme &theme = ui::Theme::current();
        const bool marked = m_entry.kind == Entry::Kind::Node
            ? m_sidebar.isMarked(m_sidebar.m_workspace.rows()[m_entry.index].id)
            : m_entry.kind == Entry::Kind::Remote
                // Las de aviso llevan la ruta de su carpeta.
                && isItem(m_sidebar.m_remoteRows[m_entry.index])
                && m_sidebar.m_remoteRows[m_entry.index].path == m_sidebar.m_markedPath;
        if (marked)
            painter.drawRoundedRect({kInset, 0, std::max(0.0, geometry().width - kInset * 2), geometry().height},
                                    {theme.mediumRadius, 0, ui::Corners::Circular}, theme.text.withAlpha(0.06));
        // Sobre lo que actúa el menú abierto, más suave que la selección, que no se mueve.
        const bool underMenu = m_entry.kind == Entry::Kind::Node
            ? m_sidebar.m_menuNode == m_sidebar.m_workspace.rows()[m_entry.index].id
            : m_entry.kind == Entry::Kind::Remote && isItem(m_sidebar.m_remoteRows[m_entry.index])
                && m_sidebar.m_menuRemote == m_sidebar.m_remoteRows[m_entry.index].path;
        if (underMenu && !marked)
            painter.drawRoundedRect({kInset, 0, std::max(0.0, geometry().width - kInset * 2), geometry().height},
                                    {theme.mediumRadius, 0, ui::Corners::Circular}, theme.text.withAlpha(0.035));
        if (receivesDrop())
            painter.drawRoundedRect({kInset, 0, std::max(0.0, geometry().width - kInset * 2), geometry().height},
                                    {theme.mediumRadius, 0, ui::Corners::Circular}, theme.highlight.withAlpha(0.35));
        if (m_entry.kind != Entry::Kind::Document)
            return;
        const OpenDocument &document = m_sidebar.m_documents[m_entry.index];
        if (document.active) {
            painter.drawRoundedRect({kInset, 0, std::max(0.0, geometry().width - kInset * 2), geometry().height},
                                    {theme.mediumRadius, 0, ui::Corners::Circular}, theme.text.withAlpha(0.06));
        }
        // Con cambios, un punto hasta que el ratón pasa por encima.
        if (document.modified && !m_hovered) {
            painter.drawRoundedRect({kInset + 9, geometry().height / 2 - 3, 6, 6},
                                    {3, 0, ui::Corners::Circular}, theme.disabledText);
        }
    }

    void pointerEnter() override { hover(true); }
    void pointerLeave() override { hover(false); }

    void pointerPress(const ui::PointerEvent &event) override
    {
        if (stale())
            return;
        m_clicks = event.clickCount;
        m_press.reset();
        if (event.button == ui::MouseButton::Left && m_entry.kind == Entry::Kind::Remote)
            m_press = event.position;
        if (event.button != ui::MouseButton::Right)
            return;
        if (m_entry.kind == Entry::Kind::Node) {
            m_sidebar.showMenu(m_sidebar.m_workspace.rows()[m_entry.index].id, *this, event.position);
        } else if (m_entry.kind == Entry::Kind::Remote) {
            // Sobre una carpeta desplegada se actualiza ella; en lo demás, todo.
            const editor::remote::TreeRow &row = m_sidebar.m_remoteRows[m_entry.index];
            using Kind = editor::remote::TreeRow::Kind;
            if (row.kind == Kind::Loading)
                return;
            const bool file = row.kind == Kind::File;
            m_sidebar.showRemoteMenu(row.expanded ? row.path : m_sidebar.m_remote->root(),
                                     file ? editor::remote::parentPath(row.path) : row.path,
                                     row.kind == Kind::Empty ? std::string() : row.path, file, false, *this,
                                     event.position);
        } else if (m_entry.kind == Entry::Kind::Server) {
            const std::string &root = m_sidebar.m_remote->root();
            m_sidebar.showRemoteMenu(root, root, {}, false, true, *this, event.position);
        }
    }

    void pointerMove(const ui::PointerEvent &event) override
    {
        if (!m_press || stale()
            || std::hypot(event.position.x - m_press->x, event.position.y - m_press->y) < kDragDistance)
            return;
        m_press.reset();
        const editor::remote::TreeRow &row = m_sidebar.m_remoteRows[m_entry.index];
        using Kind = editor::remote::TreeRow::Kind;
        if ((row.kind == Kind::File || row.kind == Kind::Directory) && m_sidebar.onDragOut)
            m_sidebar.onDragOut(row.path, *this);
    }

    void pointerRelease(const ui::PointerEvent &event) override
    {
        m_press.reset();
        const bool inside = event.position.x >= 0 && event.position.y >= 0
            && event.position.x < geometry().width && event.position.y < geometry().height;
        if (event.button != ui::MouseButton::Left || !inside || stale())
            return;
        if (m_entry.kind == Entry::Kind::Node) {
            const editor::TreeRow &row = m_sidebar.m_workspace.rows()[m_entry.index];
            // Un clic selecciona; el doble clic o el galón abren.
            const double chevron = kInset + 6 + row.depth * 12;
            const bool onChevron = row.directory && event.position.x >= chevron - 4 && event.position.x < chevron + 16;
            if (onChevron || m_clicks == 2)
                m_sidebar.activate(row.id);
            else
                m_sidebar.choose(row.id);
        } else if (m_entry.kind == Entry::Kind::Remote) {
            const editor::remote::TreeRow row = m_sidebar.m_remoteRows[m_entry.index];
            const double chevron = kInset + 6 + row.depth * 12;
            const bool directory = row.kind == editor::remote::TreeRow::Kind::Directory;
            const bool onChevron = directory && event.position.x >= chevron - 4 && event.position.x < chevron + 16;
            if (!onChevron) {
                m_sidebar.m_markedPath = row.path;
                m_sidebar.m_markedNode = 0;
            }
            if (!directory && m_clicks == 2 && m_sidebar.onOpenRemote)
                m_sidebar.onOpenRemote(row.path);
            if (directory && (onChevron || m_clicks == 2))
                m_sidebar.toggleRemote(row.path);
            else
                m_sidebar.refreshRows();
        } else if (m_entry.kind == Entry::Kind::Server) {
            if (event.position.x >= m_eject->geometry().x - 6
                && event.position.x < m_eject->geometry().x + kEjectWidth - 6 && m_sidebar.onDisconnect)
                m_sidebar.onDisconnect();
        } else if (m_entry.kind == Entry::Kind::Document && !m_sidebar.m_documents[m_entry.index].loading) {
            const editor::DocumentId id = m_sidebar.m_documents[m_entry.index].id;
            const auto &action = event.position.x < kInset + kCloseWidth ? m_sidebar.onCloseDocument
                                                                         : m_sidebar.onSelectDocument;
            if (action)
                action(id);
        }
    }

private:
    /// Sin fila propia para la raíz, la representa la del servidor.
    bool receivesDrop() const
    {
        const std::string &folder = m_sidebar.m_dropFolder;
        if (folder.empty())
            return false;
        const auto shows = [&folder](const editor::remote::TreeRow &row) {
            return row.kind == editor::remote::TreeRow::Kind::Directory && row.path == folder;
        };
        if (m_entry.kind == Entry::Kind::Remote)
            return shows(m_sidebar.m_remoteRows[m_entry.index]);
        return m_entry.kind == Entry::Kind::Server
            && std::none_of(m_sidebar.m_remoteRows.begin(), m_sidebar.m_remoteRows.end(), shows);
    }

    void hover(bool hovered)
    {
        m_hovered = hovered;
        place();
        requestPaint();
    }

    void place()
    {
        if (stale())
            return;
        const ui::Theme &theme = ui::Theme::current();
        const double width = geometry().width;
        const double height = geometry().height;
        const bool section = m_entry.kind == Entry::Kind::Section;
        const bool connecting = m_entry.kind == Entry::Kind::Connecting;
        const bool loading = m_entry.kind == Entry::Kind::Remote
            && m_sidebar.m_remoteRows[m_entry.index].kind == editor::remote::TreeRow::Kind::Loading;
        const bool waiting = connecting || loading;
        const bool nothing = m_entry.kind == Entry::Kind::Empty
            || (m_entry.kind == Entry::Kind::Remote
                && m_sidebar.m_remoteRows[m_entry.index].kind == editor::remote::TreeRow::Kind::Empty);
        const ui::Color color = section || waiting || nothing ? theme.disabledText : theme.text;
        double x = kInset + 6;

        m_lead->setVisible(false);
        m_eject->setVisible(m_entry.kind == Entry::Kind::Server);
        m_spinner->setVisible(waiting);
        m_spinner->setActive(waiting);
        m_icon->setVisible(!section && !waiting && !nothing);
        if (m_entry.kind == Entry::Kind::Document) {
            const OpenDocument &document = m_sidebar.m_documents[m_entry.index];
            m_lead->setIconName("close");
            m_lead->setColor(theme.disabledText);
            m_lead->setVisible(!document.loading && (m_hovered || !document.modified));
            m_lead->setGeometry({x, (height - 12) / 2, 12, 12});
            // En un remoto, la nube ocupa ese sitio; al pasar el ratón vuelve la «×».
            if (!m_hovered && document.upload == UploadState::Pending) {
                m_lead->setIconName("editor-cloud");
                m_lead->setVisible(true);
                m_lead->setColor(theme.text);
                m_lead->setGeometry({x - 1, (height - 14) / 2, 14, 14});
            } else if (document.loading || (!m_hovered && document.upload == UploadState::Uploading)) {
                m_lead->setVisible(false);
                m_spinner->setVisible(true);
                m_spinner->setActive(true);
                m_spinner->setGeometry({x - 2, (height - 16) / 2, 16, 16});
            }
            x += 18;
            m_icon->setIconName(fileGlyph);
        } else if (m_entry.kind == Entry::Kind::Node) {
            const editor::TreeRow &row = m_sidebar.m_workspace.rows()[m_entry.index];
            x += row.depth * 12;
            m_lead->setIconName(row.expanded ? "chevron-down" : "chevron-right");
            m_lead->setColor(theme.disabledText);
            m_lead->setVisible(row.directory);
            m_lead->setGeometry({x, (height - 12) / 2, 12, 12});
            x += 18;
            m_icon->setIconName(row.directory ? "folder" : fileGlyph);
        } else if (m_entry.kind == Entry::Kind::Remote) {
            const editor::remote::TreeRow &row = m_sidebar.m_remoteRows[m_entry.index];
            x += row.depth * 12;
            const bool directory = row.kind == editor::remote::TreeRow::Kind::Directory;
            m_lead->setIconName(row.expanded ? "chevron-down" : "chevron-right");
            m_lead->setColor(theme.disabledText);
            m_lead->setVisible(directory);
            m_lead->setGeometry({x, (height - 12) / 2, 12, 12});
            x += 18;
            m_icon->setIconName(directory ? "folder" : fileGlyph);
        } else if (m_entry.kind == Entry::Kind::Server) {
            m_icon->setIconName("editor-server");
        }
        if (m_entry.kind == Entry::Kind::Empty) {
            // Donde empezaría a verse el icono del primer archivo: un nivel más que su carpeta.
            x += 21 + (m_entry.local ? (m_sidebar.m_workspace.rows()[m_entry.index].depth + 1) * 12 : 0);
        }
        if (m_icon->isVisible()) {
            m_icon->setColor(color);
            m_icon->setGeometry({x, (height - 16) / 2, 16, 16});
            x += 22;
        }
        m_label->setColor(color);
        m_label->setWeight(section ? 700 : 400);
        const double text = m_label->sizeHint().height;
        // La remota ya trae su sangría; solo falta el margen que deja el dibujo del icono.
        if (nothing && m_entry.kind == Entry::Kind::Remote)
            x += 3;
        double room = std::max(0.0, width - x - kInset - 4);
        if (waiting) {
            // Todo el árbol: centrado. Una carpeta: donde empezaría su primer archivo.
            const double wide = std::ceil(m_label->sizeHint().width) + 2;
            if (connecting)
                x = std::max(x, std::round((width - wide - 22) / 2));
            m_spinner->setGeometry({x, (height - 16) / 2, 16, 16});
            x += 22;
            room = std::min(wide, std::max(0.0, width - x - kInset));
        }
        if (m_entry.kind == Entry::Kind::Server) {
            // El botón, junto al nombre.
            room = std::min(std::ceil(m_label->sizeHint().width) + 2, room - kEjectWidth);
            m_eject->setColor(theme.text);
            m_eject->setGeometry({x + room + 8, (height - 12) / 2, 12, 12});
        }
        m_label->setGeometry({x, (height - text) / 2, room, text});
    }

    ProjectSidebar &m_sidebar;
    ui::Icon *m_lead;
    ui::Icon *m_icon;
    ui::Label *m_label;
    ui::Icon *m_eject;
    Spinner *m_spinner;
    int m_clicks = 1;
    std::optional<cutefish::ui::PointF> m_press;
    Entry m_entry{Entry::Kind::Section};
    bool m_hovered = false;
};

ProjectSidebar::ProjectSidebar(editor::Workspace &workspace)
    : m_workspace(workspace)
{
    registerGlyphs();
    setName("editor:sidebar");
    m_list = addChild<ui::ListView>();
    m_list->setName("editor:projectList");
    m_list->setRowHeight(kRowHeight);
    m_list->setSpacing(3);
    m_list->createItem = [this]() -> std::unique_ptr<ui::View> { return std::make_unique<Row>(*this); };
    m_list->bindItem = [this](ui::View *item, std::size_t index) {
        if (index < m_entries.size())
            static_cast<Row *>(item)->bind(m_entries[index]);
    };
    m_footer = addChild<TransferView>(TransferView::Place::Sidebar);
    m_footer->onCancel = [this] {
        if (onCancelTransfer)
            onCancelTransfer();
    };
}

ProjectSidebar::~ProjectSidebar()
{
    for (auto &[id, load] : m_loads)
        load.cancel->store(true);
}

void ProjectSidebar::layout()
{
    const double below = m_footer->isVisible() ? TransferView::kSidebarHeight : 0;
    m_list->setGeometry({0, kTop, geometry().width, std::max(0.0, geometry().height - kTop - below)});
    m_footer->setGeometry({0, geometry().height - below, geometry().width, below});
    m_footer->requestLayout();
}

void ProjectSidebar::setTransfer(const std::optional<TransferProgress> &progress)
{
    const bool was = m_footer->isVisible();
    m_footer->show(progress);
    if (was != m_footer->isVisible())
        requestLayout();
}

// Translúcida y con un filo, como la del gestor de archivos.
void ProjectSidebar::paint(ui::Painter &painter)
{
    painter.fillRect(localRect(), ui::Theme::current().background.withAlpha(0.7));
    painter.fillRect({geometry().width - 1, 0, 1, geometry().height}, ui::color(ui::ColorId::HeaderSeparator));
}

void ProjectSidebar::setDocuments(std::vector<OpenDocument> documents)
{
    // Llega en cada tecla: solo se vuelve a enlazar si algo cambió.
    if (documents == m_documents)
        return;
    const auto active = [](const std::vector<OpenDocument> &list) {
        const auto found = std::find_if(list.begin(), list.end(), [](const auto &document) { return document.active; });
        return found == list.end() ? editor::DocumentId{} : found->id;
    };
    // Al cambiar de pestaña, el árbol marca otra vez su archivo.
    if (active(documents) != active(m_documents)) {
        m_markedNode = 0;
        m_markedPath.clear();
    }
    m_documents = std::move(documents);
    refreshRows();
}

const editor::TreeRow *ProjectSidebar::row(editor::NodeId id) const
{
    const auto &rows = m_workspace.rows();
    const auto found = std::find_if(rows.begin(), rows.end(), [id](const auto &row) { return row.id == id; });
    return found == rows.end() ? nullptr : &*found;
}

void ProjectSidebar::choose(editor::NodeId id)
{
    const editor::TreeRow *found = row(id);
    if (!found)
        return;
    m_markedNode = id;
    m_markedPath.clear();
    if (onPointFolder)
        onPointFolder((found->directory ? found->path : found->path.parent_path()).string());
    refreshRows();
}

bool ProjectSidebar::isMarked(editor::NodeId id) const
{
    if (!m_markedPath.empty())
        return false;
    if (m_markedNode != 0)
        return id == m_markedNode;
    const editor::TreeRow *found = row(id);
    if (!found || found->directory)
        return false;
    const auto active = std::find_if(m_documents.begin(), m_documents.end(),
                                     [](const auto &document) { return document.active; });
    if (active == m_documents.end() || active->path.empty())
        return false;
    const std::filesystem::path path = active->path;
    if (path.filename() != found->path.filename())
        return false;
    // El documento trae la ruta sin enlaces y el árbol la de la raíz tal como se abrió.
    std::error_code ignored;
    return std::filesystem::weakly_canonical(path, ignored) == std::filesystem::weakly_canonical(found->path, ignored);
}

void ProjectSidebar::activate(editor::NodeId id)
{
    const editor::TreeRow *found = row(id);
    if (!found)
        return;
    if (onPointFolder)
        onPointFolder((found->directory ? found->path : found->path.parent_path()).string());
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
    m_entries.clear();
    if (!m_documents.empty())
        m_entries.push_back({Entry::Kind::Section, 0, tr("Open Files")});
    for (std::size_t i = 0; i < m_documents.size(); ++i)
        m_entries.push_back({Entry::Kind::Document, i});
    if (!m_workspace.rows().empty())
        m_entries.push_back({Entry::Kind::Section, 0, tr("Folders")});
    for (std::size_t i = 0; i < m_workspace.rows().size(); ++i)
    {
        m_entries.push_back({Entry::Kind::Node, i});
        if (m_workspace.rows()[i].empty)
            m_entries.push_back({Entry::Kind::Empty, i, {}, true});
    }
    m_remoteRows.clear();
    if (m_remote) {
        m_entries.push_back({Entry::Kind::Section, 0, tr("Remote")});
        m_entries.push_back({Entry::Kind::Server});
        if (m_remote->refreshing()) {
            m_entries.push_back({Entry::Kind::Connecting});
        } else {
            m_remoteRows = m_remote->rows();
            // La fila del servidor ya representa «/»; una carpeta conectada sí se muestra.
            if (!m_remoteRows.empty() && m_remoteRows.front().path == "/") {
                m_remoteRows.erase(m_remoteRows.begin());
                for (editor::remote::TreeRow &row : m_remoteRows)
                    --row.depth;
            }
            for (std::size_t i = 0; i < m_remoteRows.size(); ++i)
                m_entries.push_back({Entry::Kind::Remote, i});
        }
    }
    m_list->setRowCount(m_entries.size());
    m_list->reload();
}

void ProjectSidebar::popupMenu(ui::View &source, ui::PointF position)
{
    m_menuNode.reset();
    m_menuRemote.reset();
    m_menu->onClosed = [this] {
        m_menuNode.reset();
        m_menuRemote.reset();
        m_list->requestPaint();
    };
    m_menu->popup(window(), source.mapToWindow(position));
    m_list->requestPaint();
}

void ProjectSidebar::showMenu(editor::NodeId id, ui::View &source, ui::PointF position)
{
    const editor::TreeRow *found = row(id);
    if (!found || !found->directory || !window())
        return;
    m_menu = std::make_unique<ui::Menu>();
    m_menu->addItem(tr("Find in This Folder…"), [this, path = found->path.string()] {
        if (onSearchFolder)
            onSearchFolder(path);
    });
    m_menu->addItem(tr("Refresh"), [this, id] { refreshFolder(id); });
    if (found->depth == 0)
        m_menu->addItem(tr("Remove Folder"), [this, id] { removeRoot(id); });
    popupMenu(source, position);
    m_menuNode = id;
}

void ProjectSidebar::setRemote(std::shared_ptr<editor::remote::Tree> tree, const std::string &name)
{
    if (tree == m_remote)
        return;
    // Las lecturas de la conexión anterior ya no tienen dónde entregarse.
    m_remoteLoads.clear();
    m_markedPath.clear();
    m_remote = std::move(tree);
    m_remoteName = name;
    refreshRows();
}

void ProjectSidebar::toggleRemote(const std::string &path)
{
    if (m_remote->toggle(path))
        loadRemote(path);
    else
        refreshRows();
}

void ProjectSidebar::retryRemote(const std::string &folder)
{
    if (!m_remote)
        return;
    // Una carpeta que quedó sin desplegar se despliega otra vez.
    if (folder != m_remote->root() && !m_remote->expanded(folder))
        toggleRemote(folder);
    else
        loadRemote(folder);
}

void ProjectSidebar::loadRemote(const std::string &folder)
{
    if (!m_remote)
        return;
    auto load = std::make_shared<editor::remote::TreeLoad>(*m_remote, folder);
    m_remoteLoads[folder] = cutefish::base::runInThread(
        [load] { return load->run(); },
        [this, load, folder, tree = m_remote](editor::remote::Status status) {
            if (tree != m_remote)
                return;
            load->apply(*tree);
            refreshRows();
            const auto failed = onRemoteFailure;
            // Borra esta misma función: después no se usa nada capturado.
            const std::string name = folder;
            m_remoteLoads.erase(name);
            if (!status && status.error != editor::remote::Error::Cancelled && failed)
                failed(name, status);
        });
    refreshRows();
}

void ProjectSidebar::refreshRemote(const std::string &folder)
{
    loadRemote(folder);
}

void ProjectSidebar::refreshPath(const std::string &path)
{
    std::error_code ignored;
    const auto wanted = std::filesystem::weakly_canonical(path, ignored);
    for (const editor::TreeRow &found : m_workspace.rows()) {
        if (found.directory && std::filesystem::weakly_canonical(found.path, ignored) == wanted) {
            refreshFolder(found.id);
            return;
        }
    }
}

std::string ProjectSidebar::uploadFolder(ui::PointF position) const
{
    const auto server = std::find_if(m_entries.begin(), m_entries.end(),
                                     [](const Entry &entry) { return entry.kind == Entry::Kind::Server; });
    if (!m_remote || m_remote->refreshing() || server == m_entries.end())
        return {};
    const ui::RectF list = m_list->geometry();
    if (position.y < list.y || position.y >= list.y + list.height)
        return {};
    // El título de la sección va justo antes de la fila del servidor.
    const std::size_t title = static_cast<std::size_t>(server - m_entries.begin()) - 1;
    const ui::PointF point = mapToWindow(position);
    for (std::size_t i = 0; i < m_entries.size(); ++i) {
        const ui::View *item = m_list->itemForRow(i);
        if (!item)
            continue;
        const double y = item->mapFromWindow(point).y;
        // «Remoto» es la última sección: lo que queda debajo de las filas también es suyo.
        const bool below = i + 1 == m_entries.size() && y >= item->geometry().height;
        if (!below && (y < 0 || y >= item->geometry().height + m_list->rowHeight() / 8))
            continue;
        if (i < title)
            return {};
        const Entry &entry = m_entries[i];
        if (below || entry.kind != Entry::Kind::Remote)
            return m_remote->root();
        const editor::remote::TreeRow &row = m_remoteRows[entry.index];
        return row.kind == editor::remote::TreeRow::Kind::File ? editor::remote::parentPath(row.path) : row.path;
    }
    return {};
}

void ProjectSidebar::setDropFolder(const std::string &folder)
{
    if (folder == m_dropFolder)
        return;
    m_dropFolder = folder;
    m_list->reload();
}

bool ProjectSidebar::canDrop(const ui::DropOffer &offer) const
{
    return m_remote && offer.hasMimeType(kUriList);
}

void ProjectSidebar::dragEnter(const ui::DragEvent &event)
{
    m_drag = std::make_shared<std::optional<ui::PointF>>();
    m_dragPaths.reset();
    event.offer->read(kUriList, [this, drag = std::weak_ptr(m_drag)](std::string data) {
        const auto current = drag.lock();
        if (!current)
            return;
        std::vector<std::string> paths;
        for (const std::string &url : cutefish::base::url::parseUriList(data)) {
            const auto path = cutefish::base::url::toLocalFile(url);
            // Lo que sale del árbol no se vuelve a subir.
            if (path && !(isDragCopy && isDragCopy(*path)))
                paths.push_back(*path);
        }
        m_dragPaths = std::move(paths);
        // Soltado antes de que llegara la lista.
        if (*current)
            deliverDrop(*m_dragPaths, uploadFolder(**current));
    });
}

uint32_t ProjectSidebar::dragUpdate(const ui::DragEvent &event)
{
    std::string folder = uploadFolder(event.position);
    const bool refused = m_dragPaths && m_dragPaths->empty();
    setDropFolder(refused ? std::string() : folder);
    // Nunca «mover»: el gestor de archivos borraría el original.
    return refused ? ui::NoAction : ui::CopyAction;
}

void ProjectSidebar::dragLeave()
{
    m_drag.reset();
    m_dragPaths.reset();
    setDropFolder({});
}

uint32_t ProjectSidebar::drop(const ui::DragEvent &event)
{
    setDropFolder({});
    if (!m_dragPaths) {
        if (m_drag)
            *m_drag = event.position;
        return ui::CopyAction;
    }
    deliverDrop(*m_dragPaths, uploadFolder(event.position));
    m_drag.reset();
    m_dragPaths.reset();
    return ui::CopyAction;
}

void ProjectSidebar::deliverDrop(const std::vector<std::string> &paths, const std::string &folder)
{
    if (paths.empty())
        return;
    if (folder.empty()) {
        if (onOpenDropped)
            onOpenDropped(paths);
        return;
    }
    if (onUploadDropped)
        onUploadDropped(paths, folder);
}

void ProjectSidebar::showRemoteMenu(const std::string &refresh, const std::string &upload, const std::string &row,
                                    bool file, bool server, ui::View &source, ui::PointF position)
{
    if (!window())
        return;
    m_menu = std::make_unique<ui::Menu>();
    const auto operation = [this](const char *title, RemoteAction action, const std::string &path) {
        m_menu->addItem(title, [this, action, path] {
            if (onOperation)
                onOperation(action, path);
        });
    };
    operation(tr("New File…"), RemoteAction::NewFile, upload);
    operation(tr("New Folder…"), RemoteAction::NewFolder, upload);
    m_menu->addSeparator();
    m_menu->addItem(tr("Upload Files…"), [this, upload] {
        if (onUpload)
            onUpload(upload);
    });
    m_menu->addItem(tr("Upload Folder…"), [this, upload] {
        if (onUploadFolder)
            onUploadFolder(upload);
    });
    if (!row.empty()) {
        m_menu->addItem(tr("Download To…"), [this, row] {
            if (onDownload)
                onDownload(row);
        });
        m_menu->addSeparator();
        operation(tr("Rename…"), RemoteAction::Rename, row);
        if (file) {
            operation(tr("Duplicate…"), RemoteAction::Duplicate, row);
            operation(tr("Delete…"), RemoteAction::Delete, row);
        }
        operation(tr("Copy Path"), RemoteAction::CopyPath, row);
    }
    if (server) {
        m_menu->addSeparator();
        operation(tr("Copy Path"), RemoteAction::CopyPath, upload);
    }
    if (!row.empty() || server) {
        if (!row.empty())
            m_menu->addSeparator();
        m_menu->addItem(tr("Refresh"), [this, refresh] { loadRemote(refresh); });
    }
    popupMenu(source, position);
    if (!row.empty())
        m_menuRemote = row;
}

void ProjectSidebar::selectRemote(const std::string &path)
{
    m_markedNode = 0;
    m_markedPath = path;
    refreshRows();
}
