#include "SearchArea.h"
#include "MainWindow.h"

#include "PathBar.h"
#include "RemoteStore.h"

#include "FileActions.h"
#include "FilePalette.h"
#include "EditorTheme.h"
#include "FindBar.h"
#include "LineGutter.h"
#include "ProjectSidebar.h"
#include "StatusBar.h"
#include "ui/check_box.h"
#include "base/event_loop.h"
#include "base/i18n.h"
#include "base/url.h"
#include "editor/Document.hpp"
#include "editor/Syntax.hpp"
#include "editor/TextCodec.hpp"
#include "editor/Unicode.hpp"
#include "editor/Version.hpp"
#include "ui/icon.h"
#include "ui/path.h"
#include "ui/button.h"
#include "ui/color_provider.h"
#include "ui/drag.h"
#include "ui/event.h"
#include "ui/keys.h"
#include "ui/file_drop_area.h"
#include "ui/frame_client.h"
#include "ui/header_button.h"
#include "ui/label.h"
#include "ui/layout.h"
#include "ui/menu.h"
#include "ui/scroll_view.h"
#include "ui/sidebar_divider.h"
#include "ui/painter.h"
#include "ui/theme.h"
#include "ui/window_header.h"

#include <algorithm>
#include <filesystem>
#include <utility>

namespace i18n = cutefish::i18n;
using i18n::tr;

namespace {

// Los nombres de codificación salen del motor; se listan aquí para que gettext los extraiga.
[[maybe_unused]] constexpr const char *encodingLabels[] = {
    i18n::trNoop("Western European (Windows-1252)"), i18n::trNoop("Western European (ISO-8859-1)"),
    i18n::trNoop("Western European (ISO-8859-15)"), i18n::trNoop("Western European (Mac Roman)")};

constexpr const char *tabMimeType = "application/x-code-editor-tab";

}

/// El contenido de la ventana emergente de la paleta.
// El toolkit solo nombra F1 y F4; las teclas de función son consecutivas.
static constexpr uint32_t kF3 = ui::key::F1 + 2;

/// La ventana del panel es tan alta como el panel más grande, para que todos salgan a la misma altura; lo que
/// sobra debajo es transparente y un clic ahí lo cierra.
class MainWindow::PaletteHost : public ui::View {
public:
    double height = 0;
    std::function<void()> onClickOutside;

    bool acceptsPointer() const override { return true; }

protected:
    void layout() override
    {
        for (const auto &child : children())
            child->setGeometry({0, 0, localRect().width, height});
    }
    void pointerPress(const ui::PointerEvent &event) override
    {
        if (event.position.y > height && onClickOutside)
            onClickOutside();
    }
};

/// La barra lateral a toda la altura; la cabecera va encima y el editor, a su lado.
class MainWindow::Frame : public ui::View {
public:
    static constexpr double kHeader = 40;
    /// Lo que necesita la búsqueda para caber en dos filas.
    static constexpr double kMinimumEditor = 360;

    ProjectSidebar *sidebar = nullptr;
    ui::Column *editor = nullptr;
    ui::WindowHeader *header = nullptr;
    ui::View *headerContent = nullptr;
    ui::SidebarDivider *divider = nullptr;
    double sidebarWidth = 220;
    /// El ancho con que se dibuja: cero si la barra está oculta.
    double side = 0;
    std::function<void()> onSideChanged;

protected:
    void layout() override
    {
        const double width = geometry().width;
        const double height = geometry().height;
        // En ventanas estrechas la barra cede sitio al editor.
        side = sidebar->isVisible() ? std::min(sidebarWidth, std::max(0.0, width - kMinimumEditor)) : 0;
        sidebar->setGeometry({0, 0, side, height});
        editor->setGeometry({side, kHeader, std::max(0.0, width - side), std::max(0.0, height - kHeader)});
        header->setGeometry({0, 0, width, kHeader});
        headerContent->requestLayout();
        divider->setVisible(sidebar->isVisible());
        divider->setSidebarWidth(side);
        divider->setGeometry({side - ui::SidebarDivider::kWidth / 2, 0, ui::SidebarDivider::kWidth, height});
        if (onSideChanged)
            onSideChanged();
        requestPaint();
    }

    // La ventana es translúcida con la barra a la vista: el resto va opaco.
    void paint(ui::Painter &painter) override
    {
        painter.fillRect({side, 0, std::max(0.0, geometry().width - side), geometry().height},
                         EditorTheme::windowBackground(ui::Theme::current().darkMode));
    }
};

/// El nombre del archivo que se ve, centrado sobre el editor. También recibe la pestaña de otra ventana.
class MainWindow::Header : public ui::View {
public:
    explicit Header(MainWindow &owner)
        : m_owner(owner)
    {
        m_title = addChild<ui::Label>();
        m_title->setName("editor:title");
        m_title->setElide(ui::Label::Elide::Middle);
        m_title->setVerticallyCentered(true);
        m_title->setWeight(600);
        m_cloud = addChild<ui::Icon>("editor-cloud", 14);
        m_spinner = addChild<Spinner>();
        show({}, false, UploadState::Local);
    }

    /// Las marcas de la pestaña, para cuando su fila no está a la vista.
    void show(const std::string &title, bool modified, UploadState state)
    {
        m_title->setText(title);
        m_modified = modified && state == UploadState::Local;
        m_state = state;
        requestLayout();
        requestPaint();
    }

    bool canDrop(const ui::DropOffer &offer) const override { return m_owner.acceptsTab(offer); }

    // Sin responder a cada movimiento, el toolkit rechaza la pestaña al soltarla.
    uint32_t dragUpdate(const ui::DragEvent &) override { return ui::MoveAction; }

    uint32_t drop(const ui::DragEvent &event) override { return m_owner.receiveTab(event, -1); }

protected:
    void layout() override
    {
        const Frame &frame = *m_owner.m_frame;
        const double height = geometry().height;
        // Centrado sobre el editor; sin barra lateral, sin pisar los botones de la ventana.
        const double left = std::max(frame.header->leadingInset(), frame.side) + 6 + kMarkWidth;
        const double room = std::max(0.0, geometry().width - 6 - left);
        const double width = std::min(std::ceil(m_title->sizeHint().width) + 2, room);
        const double middle = (frame.side + geometry().width) / 2;
        const double x = std::round(std::clamp(middle - width / 2, left, left + room - width));
        m_title->setGeometry({x, 0, width, height});
        m_markX = x - kMarkWidth;
        const bool cloud = m_state == UploadState::Pending;
        const bool spinning = m_state == UploadState::Uploading;
        m_cloud->setVisible(cloud);
        m_cloud->setColor(ui::Theme::current().text);
        m_cloud->setGeometry({m_markX + 1, std::round(height / 2 - 7), 14, 14});
        m_spinner->setVisible(spinning);
        m_spinner->setActive(spinning);
        m_spinner->setGeometry({m_markX, std::round(height / 2 - 8), 16, 16});
    }

    void paint(ui::Painter &painter) override
    {
        if (!m_modified)
            return;
        painter.drawRoundedRect({m_markX + 6, geometry().height / 2 - 3, 6, 6}, {3, 0, ui::Corners::Circular},
                                ui::Theme::current().disabledText);
    }

private:
    static constexpr double kMarkWidth = 22;

    MainWindow &m_owner;
    ui::Label *m_title;
    ui::Icon *m_cloud;
    Spinner *m_spinner;
    double m_markX = 0;
    bool m_modified = false;
    UploadState m_state = UploadState::Local;
};

/// La barra de pestañas y el «+», bajo el título. También recibe la pestaña de otra ventana.
class MainWindow::TabRow : public ui::View {
public:
    static constexpr double kHeight = 36;

    explicit TabRow(MainWindow &owner)
        : m_owner(owner)
    {
        tabBar = addChild<ui::WindowTabBar>();
        tabBar->setName("editor:tabs");
        m_newTab = addChild<ui::HeaderButton>("add", 32);
        m_newTab->setName("editor:newTab");
        m_newTab->onClicked = [this] { m_owner.m_files.newTab(m_owner); };
    }

    ui::WindowTabBar *tabBar;

    ui::SizeF sizeHint() const override { return {0, kHeight}; }

    /// El estado de subida de cada pestaña. La barra del toolkit solo admite texto, así que la nube y el
    /// indicador se ponen encima, en el borde derecho de la pestaña, como en Mac.
    void setUploads(std::vector<UploadState> uploads)
    {
        m_uploads = std::move(uploads);
        while (m_marks.size() < m_uploads.size()) {
            auto *cloud = addChild<ui::Icon>("editor-cloud", 14);
            cloud->setName("editor:tabCloud");
            m_marks.push_back({cloud, addChild<Spinner>()});
        }
        placeMarks();
    }

protected:
    void layout() override
    {
        const double width = geometry().width;
        const double height = geometry().height;
        const double bar = tabBar->sizeHint().height;
        const double left = 6;
        const double right = width - (4 + 32 + 4);
        tabBar->setGeometry({left, (height - bar) / 2, std::max(0.0, right - left), bar});
        placeNewTab();
    }

public:
    /// Las pestañas se deslizan al abrirse o cerrarse y el «+» las sigue cuadro a cuadro.
    void followTrack()
    {
        requestLayout();
        ui::Window *window = this->window();
        if (!window)
            return;
        if (!m_follower || m_follower->window() != window)
            m_follower = std::make_unique<TrackFollower>(window, this);
        m_follower->kick();
    }

    bool canDrop(const ui::DropOffer &offer) const override { return m_owner.acceptsTab(offer); }

    void dragEnter(const ui::DragEvent &event) override
    {
        const ui::DragSource *source = event.offer ? event.offer->localSource() : nullptr;
        if (!source)
            return;
        const auto *from = static_cast<const MainWindow *>(source->context);
        m_incoming = true;
        tabBar->beginIncoming(from->title(from->currentDocument()), event.position.x - tabBar->geometry().x);
    }

    uint32_t dragUpdate(const ui::DragEvent &event) override
    {
        tabBar->setIncomingX(event.position.x - tabBar->geometry().x);
        return ui::MoveAction;
    }

    void dragLeave() override
    {
        if (!std::exchange(m_incoming, false))
            return;
        tabBar->endIncoming(false);
    }

    uint32_t drop(const ui::DragEvent &event) override
    {
        const int index = tabBar->incomingIndex();
        m_incoming = false;
        tabBar->endIncoming(true);
        return m_owner.receiveTab(event, index);
    }

private:
    /// Reparte el cuadro después de que la barra se movió: el «+» sale al final.
    class TrackFollower final : public ui::FrameClient {
    public:
        TrackFollower(ui::Window *window, TabRow *row)
            : ui::FrameClient(window)
            , m_row(row)
        {
        }

        void kick()
        {
            // Más que lo que tarda la barra en deslizarse y asentarse.
            m_framesLeft = 40;
            startTicking();
        }

    protected:
        void tick(uint64_t) override
        {
            const double width = m_row->tabBar->trackWidth();
            m_row->requestLayout();
            // Se reinicia para que el próximo cuadro llegue después de la barra.
            stopTicking();
            if (--m_framesLeft > 0 || width != m_lastWidth)
                startTicking();
            m_lastWidth = width;
        }

    private:
        TabRow *m_row;
        int m_framesLeft = 0;
        double m_lastWidth = -1;
    };

    /// Con muchas pestañas la barra se desplaza por dentro y el «+» queda en su extremo.
    void placeMarks()
    {
        const ui::RectF bar = tabBar->geometry();
        for (std::size_t i = 0; i < m_marks.size(); ++i) {
            const UploadState state = i < m_uploads.size() && static_cast<int>(i) < tabBar->count()
                ? m_uploads[i] : UploadState::Local;
            bool fits = false;
            ui::RectF tab{};
            if (state == UploadState::Pending || state == UploadState::Uploading) {
                tab = tabBar->tabRect(static_cast<int>(i));
                // Una barra con muchas pestañas se desplaza: fuera de ella no se pinta.
                fits = tab.width > 0 && tab.x + tab.width - 24 >= 0 && tab.x + tab.width <= bar.width + 1;
            }
            const double x = std::round(bar.x + tab.x + tab.width - 24);
            const double y = std::round(bar.y + tab.y + tab.height / 2);
            m_marks[i].cloud->setVisible(fits && state == UploadState::Pending);
            m_marks[i].cloud->setColor(ui::Theme::current().text);
            m_marks[i].cloud->setGeometry({x + 1, y - 7, 14, 14});
            m_marks[i].spinner->setVisible(fits && state == UploadState::Uploading);
            m_marks[i].spinner->setActive(fits && state == UploadState::Uploading);
            m_marks[i].spinner->setGeometry({x, y - 8, 16, 16});
        }
    }

    void placeNewTab()
    {
        placeMarks();
        const double track = std::min(tabBar->trackWidth(), tabBar->geometry().width);
        const double height = geometry().height;
        m_newTab->setGeometry({tabBar->geometry().x + track + 4, (height - 32) / 2, 32, 32});
    }

    MainWindow &m_owner;
    ui::HeaderButton *m_newTab;
    struct Mark {
        ui::Icon *cloud;
        Spinner *spinner;
    };
    std::vector<Mark> m_marks;
    std::vector<UploadState> m_uploads;
    std::unique_ptr<TrackFollower> m_follower;
    bool m_incoming = false;
};

MainWindow::MainWindow(FileActions &files, editor::WindowId id)
    : m_files(files)
    , m_id(id)
{
    // Con la barra lateral al mínimo (140) el editor aún conserva su mínimo.
    // Ancho 720: con la barra de búsqueda más ancha que 660 caben en una sola fila los controles y el campo mide
    // unos 150; por debajo pasa a dos filas (tres con «Reemplazar») y a 500 el editor queda casi tapado.
    // Alto 260: con la barra en dos filas quedan unas cuatro líneas de texto, y la paleta de archivos muestra
    // más de 3 filas.
    m_window.setMinimumSize({720, 260});
    m_window.resize({720, 428});
    // El tamaño de arriba solo vale hasta que haya uno recordado.
    m_window.setRestoresSize("main");

    auto root = std::make_unique<ui::FileDropArea>();
    // Lo arrastrado del árbol remoto no se abre ni se descarga por pasar por encima.
    root->filter = [this](const std::string &url) {
        const auto path = cutefish::base::url::toLocalFile(url);
        return !path || !m_files.dragOut().contains(*path);
    };
    root->onDropped = [this](const std::vector<std::string> &urls) {
        std::vector<std::string> paths;
        for (const std::string &url : urls) {
            if (const auto path = cutefish::base::url::toLocalFile(url))
                paths.push_back(*path);
        }
        m_files.open(paths, *this);
    };

    m_frame = root->addChild<Frame>();
    m_sidebar = m_frame->addChild<ProjectSidebar>(m_workspace);
    auto *editing = m_frame->addChild<ui::Column>();
    auto *windowHeader = m_frame->addChild<ui::WindowHeader>(Frame::kHeader);
    windowHeader->setContentUnderButtons(true);
    m_frame->sidebar = m_sidebar;
    m_frame->editor = editing;
    m_frame->header = windowHeader;
    auto *header = windowHeader->setContent<Header>(*this);
    m_frame->headerContent = header;
    m_header = header;
    m_frame->divider = m_frame->addChild<ui::SidebarDivider>(140, 400, 220);
    m_frame->divider->setName("editor:sidebarDivider");
    m_frame->divider->onResized = m_frame->divider->onFinished = [this](double width) {
        m_frame->sidebarWidth = width;
        m_frame->requestLayout();
    };
    m_frame->onSideChanged = [this] { updateBackdrop(); };

    m_sidebar->setVisible(false);
    m_sidebar->onSelectDocument = [this](editor::DocumentId id) {
        post([this, id] { selectDocument(id); });
    };
    m_sidebar->onCloseDocument = [this](editor::DocumentId id) {
        post([this, id] { requestClose(id); });
    };
    m_sidebar->onOpenFile = [this](const std::string &path) {
        // Más tarde: abrir puede cambiar la ventana desde la que se pulsa.
        post([this, path] { m_files.open({path}, *this); });
    };
    m_sidebar->onError = [this](const std::string &message) { report(tr("Could not add the folder"), message); };

    m_tabRow = editing->addChild<TabRow>(*this);
    m_tabRow->setLayoutHints({.fillWidth = true});
    m_tabRow->setVisible(false);
    m_tabBar = m_tabRow->tabBar;

    m_path = editing->addChild<PathBar>();
    m_path->setLayoutHints({.fillWidth = true});
    m_path->setVisible(false);
    m_path->defer = [this](std::function<void()> work) { post(std::move(work)); };
    m_path->branch = [this](const PathSegment &segment) -> std::unique_ptr<PathBranch> {
        const std::string &profile = m_path->trail()->profile;
        if (profile.empty())
            return PathBranch::local(segment.folder);
        const MainWindow *host = connectedTo(profile);
        return host ? PathBranch::remote(*host->remoteTree(), segment.folder) : nullptr;
    };
    m_path->onOpen = [this](const std::string &file) {
        const std::string &profile = m_path->trail()->profile;
        if (profile.empty())
            m_files.open({file}, *this);
        else if (MainWindow *host = connectedTo(profile))
            m_files.edits().open(file, *host);
    };

    auto *scroll = editing->addChild<ui::ScrollView>();
    scroll->setLayoutHints({.fillWidth = true, .fillHeight = true});
    scroll->setScrollDirections(true, true);
    m_canvas = scroll->setContent<CodeCanvas>(m_files.engine(), *scroll, m_files.scrollPositions(),
                                              m_files.wrapStates());
    m_canvas->setLayoutHints({.fillWidth = true, .fillHeight = true});
    // Marca la pestaña como modificada y pone al día el título.
    m_canvas->onChange = [this] { sync(); };
    // La barra va sobre el texto: necesita el lienzo para crearse, así que este se pasa debajo después.
    m_findBar = editing->addChild<FindBar>(m_files.engine(), *m_canvas);
    editing->raiseChild(scroll);
    m_status = editing->addChild<StatusBar>();
    m_status->setLayoutHints({.fillWidth = true});
    m_status->onZoomClicked = [this] { m_canvas->resetZoom(); };
    m_canvas->onStateChanged = [this] {
        updateStatus();
        m_findBar->documentMayHaveChanged();
    };
    m_status->onIndentationClicked = [this](ui::PointF position) {
        m_indentationMenu = std::make_unique<ui::Menu>();
        fillIndentationMenu(*m_indentationMenu);
        checkIndentationMenu(*m_indentationMenu);
        m_indentationMenu->popup(&m_window, position);
    };
    m_status->onLanguageClicked = [this](ui::PointF position) { popUpLanguageMenu(position); };
    m_status->onLineEndingClicked = [this](ui::PointF position) { popUpLineEndingMenu(position); };
    m_status->onEncodingClicked = [this](ui::PointF position) { popUpEncodingMenu(position); };

    // Vive fuera del árbol hasta que se abre, y entonces en su ventana emergente.
    m_paletteHome = std::make_unique<FilePalette>(m_workspace);
    m_palette = m_paletteHome.get();
    m_palette->setVisible(false);
    m_palette->onRelayout = [this] { placePalette(); };
    m_palette->onRestoreFocus = [this] { m_canvas->setFocus(); };
    m_palette->onSelectedText = [this] { return selectedText(); };
    m_palette->onZoom = [this] { return m_canvas->zoom(); };
    m_palette->onCurrentPath = [this] {
        const editor::Document *document = m_files.engine().document(m_current);
        return document ? document->file().path.string() : std::string();
    };
    m_palette->onLoadPreview = [this](const std::filesystem::path &path, std::function<bool()> current,
                                      std::function<void(editor::DocumentId)> done) {
        m_files.loadPreview(path, std::move(current), std::move(done));
    };
    ContentPreview &preview = m_palette->preview();
    preview.attach(m_files.engine(), m_files.wrapStates());
    preview.onRelease = [files = &m_files](editor::DocumentId id) { files->releasePreview(id); };
    preview.onEdited = [this](editor::DocumentId id) { m_files.previewEdited(id, *this); };
    preview.canvas()->onUserInput = [this] { m_pointedFolder.clear(); };
    m_canvas->onUserInput = [this] { m_pointedFolder.clear(); };
    m_sidebar->onPointFolder = [this](const std::string &path) { m_pointedFolder = path; };
    m_palette->onChooseDirectory = [this](std::function<void(const std::string &)> done) {
        post([this, done] {
            m_chooser.setMode(ui::FileChooser::Mode::OpenFolder);
            m_chooser.onAccepted = [this, done](const std::vector<std::string> &paths, const std::string &) {
                post([this, done, paths] {
                    if (paths.empty())
                        return;
                    // El selector se lleva el foco y puede cerrar la paleta: se reabre en esa carpeta.
                    if (m_palette->isOpen())
                        done(paths.front());
                    else
                        openContentSearch(paths.front());
                });
            };
            m_chooser.onRejected = {};
            m_chooser.open();
        });
    };
    m_sidebar->onDisconnect = [this] { post([this] { disconnect(); }); };
    m_sidebar->onCancelTransfer = [this] { post([this] { m_files.cancelTransfer(m_id); }); };
    m_status->onCancelTransfer = m_sidebar->onCancelTransfer;
    m_sidebar->onOpenRemote = [this](const std::string &path) { m_files.edits().open(path, *this); };
    // Más tarde: el menú que lo lanza sigue abierto hasta que vuelve.
    m_sidebar->onUpload = [this](const std::string &folder) {
        post([this, folder] { m_files.transfers().upload(folder, *this); });
    };
    m_sidebar->onUploadFolder = [this](const std::string &folder) {
        post([this, folder] { m_files.transfers().uploadFolder(folder, *this); });
    };
    m_sidebar->onOperation = [this](RemoteAction action, const std::string &path) {
        post([this, action, path] { m_files.operations().perform(action, path, *this); });
    };
    m_sidebar->isDragCopy = [this](const std::string &path) { return m_files.dragOut().contains(path); };
    m_sidebar->onDragOut = [this](const std::string &path, ui::View &source) { dragOut(path, source); };
    m_sidebar->onUploadDropped = [this](const std::vector<std::string> &paths, const std::string &folder) {
        post([this, paths, folder] { m_files.transfers().upload(paths, folder, *this); });
    };
    m_sidebar->onOpenDropped = [this](const std::vector<std::string> &paths) {
        post([this, paths] { m_files.open(paths, *this); });
    };
    m_sidebar->onDownload = [this](const std::string &path) {
        post([this, path] { m_files.transfers().download(path, *this); });
    };
    m_sidebar->onRemoteFailure = [this](const std::string &folder, const editor::remote::Status &status) {
        ask(tr("Could not open the folder"),
            folder + "\n\n" + remoteCause(status.error, status.detail, true), {tr("Cancel"), tr("Retry")},
            [this, folder](int choice) {
                if (choice == 1)
                    m_sidebar->retryRemote(folder);
            });
    };
    m_sidebar->onSearchFolder = [this](const std::string &path) { openContentSearch(path); };
    m_palette->onUnsavedTexts = [this] { return m_files.engine().unsavedTexts(); };
    m_palette->onReplace = [this](FilePalette::ReplaceOrder order, FileActions::Replaced done) {
        m_files.replaceInFiles({std::move(order.files), std::move(order.query), std::move(order.text), order.options,
                                std::move(order.only), order.previewed},
                               m_id, std::move(done));
    };
    m_palette->onConfirmReplace = [this](const std::string &question, std::function<void()> accept) {
        ask(question, tr("The files open in tabs with unsaved changes."), {tr("Cancel"), tr("Replace All")},
            [accept = std::move(accept)](int choice) {
                if (choice == 1)
                    accept();
            });
    };
    m_palette->onReport = [this](const std::string &title, const std::string &text) { report(title, text); };
    m_palette->onCountStart = [this](std::function<void()> accept, std::function<void()> cancel) {
        // Tres líneas desde el principio: el aviso no cambia de alto al terminar de contar.
        const std::string text = std::string(tr("Counting matches")) + "\n \n"
            + std::string(tr("The files open in tabs with unsaved changes."));
        const bool free = !m_dialog;
        ask(tr("Replace All"), text, {tr("Cancel"), tr("Replace All")},
            [accept = std::move(accept), cancel = std::move(cancel)](int choice) {
                if (choice == 1)
                    accept();
                else
                    cancel();
            });
        if (free)
            updateDialog(text, false);
    };
    m_palette->onCountUpdate = [this](const std::string &text, bool ready) { updateDialog(text, ready); };
    m_palette->onCountEnd = [this] { answerDialog(-1); };
    m_palette->onOpenMatch = [this](const ContentMatch &match, const std::string &query, bool edited) {
        // Más tarde: abrir puede cambiar la ventana desde la que se acepta.
        post([this, match, query, edited] {
            // Ya abierto, aunque se haya borrado del disco: se va a su pestaña.
            std::error_code ignored;
            const std::filesystem::path wanted = std::filesystem::weakly_canonical(match.path, ignored);
            for (MainWindow *window : m_files.windows()) {
                for (const editor::DocumentId id : window->m_tabs) {
                    const editor::Document *document = m_files.engine().document(id);
                    if (!document || document->file().path != wanted)
                        continue;
                    window->selectDocument(id);
                    window->window().activate();
                    window->showMatch(id, match, query, edited);
                    return;
                }
            }
            m_files.open({match.path.string()}, *this, [files = &m_files, match, query, edited](editor::DocumentId id) {
                if (MainWindow *owner = files->windowOf(id))
                    owner->showMatch(id, match, query, edited);
            });
        });
    };
    m_canvas->dismissPalette = [this] {
        if (!m_palette->isOpen())
            return false;
        m_palette->close(false);
        return true;
    };
    m_palette->onCurrentLine = [this] { return m_canvas->currentLineQuery(); };
    m_palette->onLineTarget = [this](const std::string &query) { return m_canvas->lineTarget(query); };
    m_palette->onLinePreview = [this](std::optional<editor::TextPosition> position) { m_canvas->preview(position); };
    m_palette->onLineAccept = [this](editor::TextPosition position) { m_canvas->jumpTo(position); };
    m_canvas->onDocumentLeaving = [this] {
        if (m_palette->isLineMode())
            m_palette->close();
    };
    m_palette->onAddFolder = [this] { post([this] { chooseFolder(); }); };
    m_palette->onOpenFile = [this](const std::string &path) {
        // Más tarde: abrir puede cambiar la ventana desde la que se acepta.
        post([this, path] { m_files.open({path}, *this); });
    };

    m_window.setContentView(std::move(root));

    // Una pestaña sola no se arrastra por la barra: mueve la ventana.
    m_tabBar->setLoneTabDraggable(false);
    m_tabBar->onCurrentChanged = [this](int index) {
        if (index >= 0 && index < static_cast<int>(m_tabs.size()))
            selectDocument(m_tabs[index]);
    };
    m_tabBar->onCloseRequested = [this](int index) {
        if (index < 0 || index >= static_cast<int>(m_tabs.size()))
            return;
        // Más tarde: cerrar quita la pestaña desde cuyo manejador se llama.
        post([this, document = m_tabs[index]] { requestClose(document); });
    };
    m_tabBar->onMoveRequested = [this](int from, int to) { moveTab(from, to); };
    m_tabBar->onDetachRequested = [this](int index, ui::PointF position) {
        // Sin otra ventana a la que ir, una pestaña sola solo mueve la suya.
        // Una ventana conectada no entrega su única pestaña: se cerraría con su conexión.
        if (m_tabs.size() < 2 && (m_files.windows().size() < 2 || isConnected())) {
            m_tabBar->cancelDetach();
            m_window.startMove();
            return;
        }
        // Más tarde, por la misma razón que al cerrar.
        post([this, index, position] { detachTab(index, position); });
    };

    m_window.onCloseRequested = [this] { m_files.closeWindow(m_id); };
    // Con la ventana emergente abierta, un clic en esta la cierra.
    m_window.onPointerPressed = [this](ui::PointF, ui::MouseButton) {
        if (m_remote->isOpen())
            m_remote->dismiss();
        if (m_palette->isOpen())
            m_palette->close(false);
    };

    m_window.onActiveChanged = [this] {
        if (m_window.isActive() && m_popup && m_palette->isOpen() && !m_dialog)
            post([this] { reopenPalette(); });
    };

    m_remote = std::make_unique<ServerPalette>(m_window, static_cast<std::uint64_t>(m_id));
    m_remote->onManage = [this] { m_servers.open(m_window); };
    m_remote->onSwitch = [this](std::function<void()> then) { m_files.disconnect(m_id, std::move(then)); };
    m_remote->onReport = [this](const std::string &title, const std::string &text) { report(title, text); };
    m_remote->onChanged = [this] {
        m_sidebar->setRemote(m_remote->tree(), m_remote->name());
        // Al conectar, la barra lateral se abre.
        if (m_remote->connected() && !m_sidebar->isVisible())
            toggleSidebar();
        if (m_remoteMenu)
            m_remoteMenu->setItemEnabled(m_disconnectItem, m_remote->connected());
    };
    RemoteStore::shared().showWindow = [&files = m_files](editor::remote::Connections::Window window) {
        if (MainWindow *target = files.window(static_cast<editor::WindowId>(window)))
            target->activate();
    };

    addShortcuts(m_window);
    buildMenu();
}

/// Los atajos son de cada ventana: la de la paleta recibe el teclado mientras está abierta.
void MainWindow::addShortcuts(ui::Window &window)
{
    const auto shortcut = [this, &window](uint32_t modifiers, uint32_t key, std::function<void()> action) {
        // Más tarde: la acción puede destruir esta ventana.
        window.addShortcut(modifiers, key, [this, action = std::move(action)] {
            // La orden actúa sobre el documento ya cerrada la etiqueta que se escribía.
            m_canvas->finishTagWrap();
            post(action);
        });
    };
    shortcut(ui::ControlModifier, 'b', [this] { toggleSidebar(); });
    shortcut(ui::ControlModifier | ui::ShiftModifier, 'o', [this] { chooseFolder(); });
    shortcut(ui::ControlModifier, 'f', [this] { openFind(); });
    shortcut(ui::ControlModifier, 'r', [this] { openFind(true); });
    shortcut(0, kF3, [this] { findStep(false); });
    shortcut(ui::ShiftModifier, kF3, [this] { findStep(true); });
    shortcut(ui::ControlModifier | ui::AltModifier | ui::ShiftModifier, 'j', [this] { selectAllOccurrences(); });
    shortcut(ui::ControlModifier | ui::ShiftModifier, 'f', [this] { openContentSearch(); });
    shortcut(ui::ControlModifier | ui::ShiftModifier, 'r', [this] { openContentSearch({}, true); });
    shortcut(ui::ControlModifier | ui::AltModifier, 's', [this] { m_files.saveAll(*this); });
    shortcut(ui::ControlModifier, 'p', [this] { openPalette(); });
    shortcut(ui::ControlModifier, 'k', [this] { browseServers(); });
    shortcut(ui::ControlModifier, 'g', [this] { openLinePalette(); });
    shortcut(ui::ControlModifier | ui::AltModifier, 'j', [this] { m_canvas->surround(); });
    shortcut(ui::ControlModifier | ui::AltModifier, '[', [this] { m_canvas->foldBlock(); });
    shortcut(ui::ControlModifier | ui::AltModifier, ']', [this] { m_canvas->unfoldBlock(); });
    shortcut(ui::ControlModifier, 't', [this] { m_files.newTab(*this); });
    shortcut(ui::ControlModifier, 'n', [this] { m_files.newWindow().show(); });
    shortcut(ui::ControlModifier, 'o', [this] { chooseFiles(); });
    shortcut(ui::ControlModifier, 's', [this] { saveFocused(false); });
    shortcut(ui::ControlModifier | ui::ShiftModifier, 's', [this] { saveFocused(true); });
    // Desde la paleta, Ctrl+W la cierra a ella y no al documento de detrás.
    shortcut(ui::ControlModifier, 'w', [this, palette = &window != &m_window] {
        if (!palette)
            requestClose(m_current);
        else
            m_palette->close();
    });
    shortcut(ui::ControlModifier, 'q', [this] { m_files.quit(); });
}

void MainWindow::placePalette()
{
    if (!m_palette->isOpen()) {
        // Más tarde: se puede estar cerrando desde una tecla de la propia ventana del panel.
        if (m_popup)
            post([this] {
                if (!m_palette->isOpen())
                    dropPalettePopup();
            });
        return;
    }
    constexpr double kMargin = 8;
    const ui::SizeF screen = m_window.availableSize();
    const double available = screen.height - 2 * kMargin;
    const double height = m_palette->preferredHeight(available);
    const double wide = m_palette->isLineDialog() ? 340.0 : 600.0;
    const ui::SizeF size{std::min(wide, screen.width - 2 * kMargin),
                         std::max(height, m_palette->fullHeight(available))};
    if (!m_popup) {
        auto host = std::make_unique<PaletteHost>();
        host->addChild(std::move(m_paletteHome));
        openPaletteWindow(std::move(host), size);
    } else if (m_popup->size().width != size.width) {
        // Otra clase de panel: una ventana nueva, para que salga centrada.
        movePaletteWindow(size);
    } else {
        m_popup->resize(size);
    }
    m_popupHost->height = height;
    shapePalette();
    m_popupHost->requestLayout();
}

/// El filo y la sombra siguen al panel y no a la ventana.
void MainWindow::shapePalette()
{
    ui::Path body;
    const double radius = ui::Theme::current().mediumRadius * 1.5;
    body.addRoundedRect({0, 0, m_popup->size().width, m_popupHost->height}, radius, radius);
    m_popup->setBodyShape(body);
}

/// Una ventana hija y no una emergente: esa la cierra el compositor al cambiar de aplicación. Él la centra
/// sobre el editor.
void MainWindow::openPaletteWindow(std::unique_ptr<PaletteHost> host, ui::SizeF size)
{
    m_popup = std::make_unique<ui::Window>();
    m_popup->setTitle(EDITOR_DISPLAY_NAME);
    m_popup->setTransientParent(&m_window, false);
    m_popup->setSkipTaskbar(true);
    m_popup->setUserResizable(false);
    m_popup->setBackgroundColor(ui::Color{0, 0, 0, 0});
    m_popupHost = host.get();
    m_popupHost->onClickOutside = [this] { m_palette->close(); };
    m_popup->setContentView(std::move(host));
    m_popup->onCloseRequested = [this] { m_palette->close(false); };
    addShortcuts(*m_popup);
    m_popup->resize(size);
    m_popup->show();
}

/// Al volver a la aplicación, el compositor da el teclado al editor y no lo cede a una ventana ya abierta:
/// el panel pasa a una nueva.
void MainWindow::reopenPalette()
{
    if (!m_popup || !m_palette->isOpen())
        return;
    const FilePalette::Focus part = m_palette->focusedPart();
    movePaletteWindow(m_popup->size());
    m_palette->restoreFocus(part);
}

/// La vieja se destruye después: puede ser la que está atendiendo el evento, y sin ella antes de abrir la
/// nueva el editor volvería a activarse.
void MainWindow::movePaletteWindow(ui::SizeF size)
{
    auto host = std::make_unique<PaletteHost>();
    host->height = m_popupHost->height;
    m_palette->hideErrors();
    host->addChild(m_popupHost->takeChild(m_palette));
    m_popup->hide();
    std::shared_ptr<ui::Window> old = std::move(m_popup);
    openPaletteWindow(std::move(host), size);
    shapePalette();
    m_palette->restoreErrors();
    post([old] {});
}

void MainWindow::dropPalettePopup()
{
    if (!m_popup)
        return;
    m_palette->hideErrors();
    std::unique_ptr<ui::View> palette = m_popupHost->takeChild(m_palette);
    m_paletteHome.reset(static_cast<FilePalette *>(palette.release()));
    m_popupHost = nullptr;
    m_popup.reset();
}

MainWindow::~MainWindow()
{
    // La ventana no es dueña del menú y este se destruye antes que ella.
    m_window.setMainMenu(nullptr);
    m_servers.close();
    m_remote.reset();
    // Sus globos son ventanas hijas: se quitan antes que las suyas.
    m_palette->hideErrors();
    m_findBar->hideErrors();
}

/// El menú que muestra la barra del escritorio. Sus atajos solo se anuncian:
/// los atienden la ventana y el editor.
void MainWindow::buildMenu()
{
    m_menu = std::make_unique<ui::Menu>();
    const uint32_t control = ui::ControlModifier;
    const uint32_t shift = ui::ControlModifier | ui::ShiftModifier;

    const auto add = [this](ui::Menu *menu, const std::string &text, std::function<void()> action,
                            const std::string &key = {}, uint32_t modifiers = 0) {
        const std::size_t index = menu->addItem(text, [this, action = std::move(action)] {
            // Con un diálogo abierto, la ventana no admite órdenes.
            if (!m_dialog && !m_chooser.isOpen()) {
                m_canvas->finishTagWrap();
                post(action);
            }
        });
        if (!key.empty())
            menu->setItemKeyEquivalent(index, key, modifiers);
    };
    // Las órdenes de edición son las mismas teclas que ya entiende el editor.
    const auto edit = [this, &add](ui::Menu *menu, const std::string &text, char key, uint32_t modifiers) {
        add(menu, text, [this, key, modifiers] {
            ui::KeyEvent event;
            event.key = ui::key::letter(key);
            event.modifiers = modifiers;
            m_canvas->setFocus();
            m_canvas->keyPress(event);
        }, std::string(1, key), modifiers);
    };

    ui::Menu *application = m_menu->addSubmenu(EDITOR_DISPLAY_NAME);
    application->setRole(ui::MenuRole::Application);
    add(application, i18n::format(tr("About {name}"), {{"name", EDITOR_DISPLAY_NAME}}), [this] { showAbout(); });
    application->addSeparator();
    add(application, i18n::format(tr("Quit {name}"), {{"name", EDITOR_DISPLAY_NAME}}), [this] { m_files.quit(); }, "q", control);

    ui::Menu *file = m_menu->addSubmenu(tr("File"));
    add(file, tr("New Tab"), [this] { m_files.newTab(*this); }, "t", control);
    add(file, tr("New Window"), [this] { m_files.newWindow().show(); }, "n", control);
    file->addSeparator();
    add(file, tr("Open…"), [this] { chooseFiles(); }, "o", control);
    add(file, tr("Open Folder…"), [this] { chooseFolder(); }, "o", shift);
    m_remoteMenu = file->addSubmenu("FTP/SFTP");
    add(m_remoteMenu, tr("Connect to Server…"), [this] { browseServers(); }, "k", control);
    m_remoteMenu->addItem(tr("Manage Servers…"), [this] { m_servers.open(m_window); });
    m_disconnectItem = m_remoteMenu->addItem(tr("Disconnect"), [this] { disconnect(); });
    m_remoteMenu->setItemEnabled(m_disconnectItem, false);
    file->addSeparator();
    add(file, tr("Save"), [this] { saveFocused(false); }, "s", control);
    add(file, tr("Save As…"), [this] { saveFocused(true); }, "s", shift);
    add(file, tr("Save All"), [this] { m_files.saveAll(*this); }, "s", control | ui::AltModifier);
    file->addSeparator();
    add(file, tr("Close Tab"), [this] { requestClose(m_current); }, "w", control);

    ui::Menu *editing = m_menu->addSubmenu(tr("Edit"));
    edit(editing, tr("Undo"), 'z', control);
    edit(editing, tr("Redo"), 'z', shift);
    editing->addSeparator();
    edit(editing, tr("Cut"), 'x', control);
    edit(editing, tr("Copy"), 'c', control);
    edit(editing, tr("Paste"), 'v', control);
    edit(editing, tr("Select All"), 'a', control);
    editing->addSeparator();
    add(editing, tr("Find…"), [this] { openFind(); }, "f", control);
    add(editing, tr("Replace…"), [this] { openFind(true); }, "r", control);
    add(editing, tr("Find Next"), [this] { findStep(false); }, "F3");
    add(editing, tr("Find Previous"), [this] { findStep(true); }, "F3", ui::ShiftModifier);
    add(editing, tr("Select All Occurrences"), [this] { selectAllOccurrences(); }, "j",
        control | ui::AltModifier | ui::ShiftModifier);
    add(editing, tr("Find in Files…"), [this] { openContentSearch(); }, "f", control | ui::ShiftModifier);
    add(editing, tr("Replace in Files…"), [this] { openContentSearch({}, true); }, "r", control | ui::ShiftModifier);
    add(editing, tr("Go to File…"), [this] { openPalette(); }, "p", control);
    add(editing, tr("Go to Line…"), [this] { openLinePalette(); }, "g", control);
    add(editing, tr("Surround With…"), [this] { m_canvas->surround(); }, "j", control | ui::AltModifier);
    edit(editing, tr("Jump to Matching Bracket"), 'm', control);
    edit(editing, tr("Select Next Occurrence"), 'd', control);
    add(editing, tr("Expand Abbreviation"), [this] {
        m_canvas->setFocus();
        m_canvas->expandAbbreviation();
    }, "e", control | ui::AltModifier);

    ui::Menu *view = m_menu->addSubmenu(tr("View"));
    add(view, tr("Show or Hide Sidebar"), [this] { toggleSidebar(); }, "b", control);
    add(view, tr("Show Line Numbers"), [this] { toggleLineNumbers(); });
    add(view, tr("Word Wrap"), [this] { m_canvas->setWraps(!m_canvas->wraps()); });
    add(view, tr("Show Tab Bar"), [this] {
        m_showTabs = !m_showTabs;
        updateDocuments();
    });
    add(view, tr("Fold"), [this] { m_canvas->foldBlock(); }, "[", control | ui::AltModifier);
    add(view, tr("Unfold"), [this] { m_canvas->unfoldBlock(); }, "]", control | ui::AltModifier);
    view->addSeparator();
    view->onAboutToShow = [this, view] {
        view->setItemChecked(1, LineGutter::isShown());
        view->setItemChecked(2, m_canvas->wraps());
        view->setItemChecked(3, m_tabRow->isVisible());
        // Con dos o más, la fila no se puede ocultar.
        view->setItemEnabled(3, m_tabs.size() < 2);
    };
    const auto zoom = [this, &add, view, control](const std::string &text, char key) {
        add(view, text, [this, key, control] {
            ui::KeyEvent event;
            event.key = key;
            event.modifiers = control;
            m_canvas->keyPress(event);
        }, std::string(1, key), control);
    };
    // Como el menú Ver › Indentación de Sublime Text.
    ui::Menu *indentation = view->addSubmenu(tr("Indentation"));
    fillIndentationMenu(*indentation);
    indentation->onAboutToShow = [this, indentation] { checkIndentationMenu(*indentation); };
    view->addSeparator();
    zoom(tr("Increase Text Size"), '+');
    zoom(tr("Decrease Text Size"), '-');
    zoom(tr("Reset Text Size"), '0');

    ui::Menu *windows = m_menu->addSubmenu(tr("Window"));
    windows->setRole(ui::MenuRole::Windows);
    add(windows, tr("Minimize"), [this] { m_window.minimize(); });
    add(windows, "Zoom", [this] { m_window.setMaximized(!m_window.states().maximized); });
    windows->addSeparator();
    add(windows, tr("Move Tab to New Window"), [this] { moveCurrentTabToNewWindow(); });
    windows->onAboutToShow = [this, windows] { windows->setItemEnabled(3, m_tabs.size() > 1); };

    m_window.setMainMenu(m_menu.get());
}

void MainWindow::showAbout()
{
    if (!m_about) {
        m_about = std::make_unique<ui::AboutDialog>(&m_window);
        m_about->setName(EDITOR_DISPLAY_NAME);
        // Los mismos párrafos que el «Acerca de» del Mac, separados por una línea en blanco.
        m_about->setDescription(i18n::format(tr("Version {version}"), {{"version", editor::version::display()}}) + "\n\n"
                                + tr("A code editor with a shared C++ engine for macOS and Cutefish.") + "\n\n"
                                + tr("Copyright © 2026 Edgar Tec. BSD 3-Clause License (LICENSE).") + "\n\n"
                                + tr("Third-party notices are in THIRD_PARTY_NOTICES.md, inside the package."));
        // El icono se busca por nombre en el tema: existe cuando la aplicación está instalada.
        m_about->setIconSource(EDITOR_EXECUTABLE);
        // Sin esto el diálogo enlaza a cutefish.org, que no es la página de esta aplicación.
        m_about->setLink("");
        m_about->onClosed = [this] { post([this] { m_about.reset(); }); };
    }
    m_about->show();
}

// Buscar y Goto Anything no capturan texto a la vez: abrir uno cierra el otro.
void MainWindow::openFind(bool replace)
{
    m_palette->close(false);
    m_findBar->open(replace);
}

void MainWindow::findStep(bool backwards)
{
    m_palette->close(false);
    m_findBar->step(backwards);
}

void MainWindow::selectAllOccurrences()
{
    m_palette->close(false);
    m_findBar->selectAllOccurrences();
}

void MainWindow::openPalette()
{
    m_findBar->close();
    m_palette->open();
}

std::string MainWindow::selectedText() const
{
    const editor::Document *document = m_files.engine().document(m_current);
    return document ? document->buffer().text(document->primaryRange()) : std::string();
}

void MainWindow::openContentSearch(const std::string &directory, bool replace)
{
    m_findBar->close();
    // Como en PhpStorm: si lo último fue la barra lateral, se busca en la carpeta que se señaló en ella.
    const std::string pointed = directory.empty() ? m_pointedFolder : directory;
    m_pointedFolder.clear();
    m_palette->openContent({}, {}, pointed, replace);
}

void MainWindow::closePalette()
{
    m_palette->close(false);
}

void MainWindow::previewChanged(editor::DocumentId id)
{
    if (id == m_current)
        m_canvas->textEdited();
    else
        sync();
}

void MainWindow::saveFocused(bool as)
{
    const editor::DocumentId id = m_palette->focusedPreview().value_or(m_current);
    // En la vista previa sin cambios no hay nada que escribir.
    if (!m_files.engine().tabs().owner(id))
        return;
    if (as)
        m_files.saveAs(id);
    else
        m_files.save(id);
}

void MainWindow::showMatch(editor::DocumentId id, const ContentMatch &match, const std::string &query, bool edited)
{
    const editor::Document *document = m_files.engine().document(id);
    if (!document || id != m_current)
        return;
    const int line = match.row.line;
    // Lo cambió el usuario en la vista previa: se va ahí aunque la coincidencia ya no esté.
    if (edited) {
        m_canvas->setFocus();
        m_canvas->jumpTo(m_canvas->clamped({line, match.column()}));
        return;
    }
    // Cambió entre la búsqueda y la apertura: se busca otra vez para elegir.
    if (line >= document->buffer().lineCount() || !match.stillMatches(document->buffer().line(line))) {
        m_palette->openContent(query, tr("The file changed"));
        return;
    }
    m_canvas->setFocus();
    m_canvas->jumpTo({line, match.column()});
}

void MainWindow::openLinePalette()
{
    m_findBar->close();
    m_palette->openLine();
}

void MainWindow::moveCurrentTabToNewWindow()
{
    if (m_tabs.size() < 2)
        return;
    const editor::DocumentId document = m_current;
    MainWindow &other = m_files.newEmptyWindow();
    other.m_window.resize(m_window.size());
    m_files.engine().tabs().move(document, other.m_id, 0);
    sync();
    other.sync();
    other.show();
}

void MainWindow::show()
{
    m_window.show();
    m_canvas->setFocus();
}

void MainWindow::post(std::function<void()> task)
{
    cutefish::base::EventLoop::current()->post(
        [task = std::move(task), alive = std::weak_ptr<bool>(m_alive)] {
            if (!alive.expired())
                task();
        });
}

void MainWindow::browseServers()
{
    m_palette->close(false);
    m_remote->browse();
}

void MainWindow::disconnect()
{
    m_files.disconnect(m_id);
}

void MainWindow::dropConnection()
{
    m_remote->disconnect();
}

std::string MainWindow::title(editor::DocumentId id) const
{
    const editor::Document *document = m_files.engine().document(id);
    if (!document || document->file().path.empty())
        return tr("Untitled");
    return document->file().path.filename().string();
}

void MainWindow::sync()
{
    const std::vector<editor::DocumentId> tabs = m_files.engine().tabs().tabs(m_id);
    for (int i = static_cast<int>(m_tabs.size()) - 1; i >= 0; --i) {
        if (std::find(tabs.begin(), tabs.end(), m_tabs[i]) == tabs.end()) {
            m_tabBar->removeTab(i);
            m_tabs.erase(m_tabs.begin() + i);
        }
    }
    for (std::size_t i = 0; i < tabs.size(); ++i) {
        if (i < m_tabs.size() && m_tabs[i] == tabs[i])
            continue;
        const auto found = std::find(m_tabs.begin() + i, m_tabs.end(), tabs[i]);
        if (found != m_tabs.end()) {
            m_tabBar->moveTab(static_cast<int>(found - m_tabs.begin()), static_cast<int>(i));
            m_tabs.erase(found);
        } else {
            m_tabBar->insertTab(static_cast<int>(i), title(tabs[i]));
        }
        m_tabs.insert(m_tabs.begin() + i, tabs[i]);
    }
    for (std::size_t i = 0; i < m_tabs.size(); ++i) {
        const editor::Document *document = m_files.engine().document(m_tabs[i]);
        m_tabBar->setTabTitle(static_cast<int>(i), title(m_tabs[i]));
        m_tabBar->setTabModified(static_cast<int>(i), document && document->modified());
    }
    if (std::find(m_tabs.begin(), m_tabs.end(), m_current) == m_tabs.end())
        m_current = m_tabs.empty() ? 0 : m_tabs[std::max(0, m_tabBar->currentIndex())];
    if (m_current != 0)
        selectDocument(m_current);
    else
        updateDocuments();
    updateStatus();
    std::vector<UploadState> uploads;
    for (const editor::DocumentId id : m_tabs) {
        const editor::Document *document = m_files.engine().document(id);
        uploads.push_back(m_files.edits().state(id, document && document->modified()));
    }
    m_tabRow->setUploads(std::move(uploads));
    m_tabRow->followTrack();
}

void MainWindow::selectDocument(editor::DocumentId id)
{
    const auto found = std::find(m_tabs.begin(), m_tabs.end(), id);
    if (found == m_tabs.end())
        return;
    m_current = id;
    m_tabBar->setCurrentIndex(static_cast<int>(found - m_tabs.begin()));
    m_canvas->setDocument(id);
    m_findBar->setDocument(id);
    updateStatus();
    m_window.setTitle(title(id) + " — " + EDITOR_DISPLAY_NAME + " " + editor::version::display());
    updateDocuments();
    updatePath();
}

MainWindow *MainWindow::connectedTo(const std::string &profile)
{
    if (isConnected() && remoteProfile() == profile)
        return this;
    for (MainWindow *other : m_files.windows()) {
        if (other->isConnected() && other->remoteProfile() == profile)
            return other;
    }
    return nullptr;
}

void MainWindow::updatePath()
{
    std::optional<PathTrail> trail;
    const std::string profile = m_files.edits().profile(m_current);
    if (!profile.empty()) {
        const MainWindow *host = connectedTo(profile);
        trail = PathTrail::remote(m_files.edits().path(m_current), profile, m_files.edits().server(m_current),
                                  host ? host->remoteTree()->root() : std::string());
    } else if (const editor::Document *document = m_files.engine().document(m_current);
               document && !document->file().path.empty()) {
        trail = PathTrail::local(document->file().path.string());
    }
    m_path->setTrail(std::move(trail));
}

void MainWindow::updateDocuments()
{
    std::vector<OpenDocument> documents;
    for (const editor::DocumentId id : m_tabs) {
        const editor::Document *document = m_files.engine().document(id);
        const bool modified = document && document->modified();
        const UploadState upload = m_files.edits().state(id, modified);
        // La copia de un archivo remoto no es una ruta que enseñar ni marcar en el árbol local.
        documents.push_back({id, title(id), modified, id == m_current,
                             document && upload == UploadState::Local ? document->file().path.string()
                                                                      : std::string(),
                             upload});
    }
    for (OpenDocument &document : m_files.edits().loading(id()))
        documents.push_back(std::move(document));
    m_sidebar->setDocuments(std::move(documents));
    updateTitle();
}

void MainWindow::updateTitle()
{
    m_tabRow->setVisible(m_showTabs || m_tabs.size() > 1);
    const editor::Document *document = m_files.engine().document(m_current);
    const bool modified = document && document->modified();
    // Con la fila a la vista, las marcas ya van en la pestaña.
    const bool marked = document && !m_tabRow->isVisible();
    m_header->show(document ? title(m_current) : std::string(), marked && modified,
                   marked ? m_files.edits().state(m_current, modified) : UploadState::Local);
}

bool MainWindow::acceptsTab(const ui::DropOffer &offer) const
{
    const ui::DragSource *source = offer.localSource();
    return source && offer.hasMimeType(tabMimeType) && source->context && source->context != this;
}

uint32_t MainWindow::receiveTab(const ui::DragEvent &event, int index)
{
    const ui::DragSource *source = event.offer ? event.offer->localSource() : nullptr;
    if (!source)
        return ui::NoAction;
    auto *from = static_cast<MainWindow *>(const_cast<void *>(source->context));
    const editor::DocumentId id = from->currentDocument();
    const std::size_t at = index < 0 ? m_tabs.size() : static_cast<std::size_t>(index);
    if (!m_files.engine().tabs().move(id, m_id, at))
        return ui::NoAction;
    from->sync();
    sync();
    selectDocument(id);
    m_window.activate();
    return ui::MoveAction;
}

// El desenfoque del escritorio va solo detrás de la barra, como en el gestor de archivos.
void MainWindow::updateBackdrop()
{
    const double side = m_frame->side;
    if (side <= 0) {
        m_window.setBackgroundColor(EditorColor::WindowBackground);
        m_window.setBackgroundBlur({}, 0);
        return;
    }
    const double radius = ui::Theme::current().windowRadius;
    m_window.setBackgroundColor(ui::ColorId::TranslucentWindowBackground);
    m_window.setBackgroundBlur({0, 0, std::min(m_window.size().width, side + radius), m_window.size().height},
                               radius);
}

void MainWindow::requestClose(editor::DocumentId id)
{
    m_files.closeDocument(id);
}

void MainWindow::moveTab(int from, int to)
{
    const int count = static_cast<int>(m_tabs.size());
    if (from < 0 || from >= count || to < 0 || to >= count)
        return;
    const editor::DocumentId id = m_tabs[from];
    m_files.engine().tabs().move(id, m_id, static_cast<std::size_t>(to));
    m_tabBar->moveTab(from, to);
    m_tabs.erase(m_tabs.begin() + from);
    m_tabs.insert(m_tabs.begin() + to, id);
    m_tabRow->followTrack();
}

void MainWindow::detachTab(int index, ui::PointF position)
{
    if (index < 0 || index >= static_cast<int>(m_tabs.size())) {
        m_tabBar->cancelDetach();
        return;
    }
    const editor::DocumentId document = m_tabs[index];
    // Una pestaña sola viaja con su ventana; las demás estrenan una.
    MainWindow *carried = this;
    if (m_tabs.size() > 1) {
        carried = &m_files.newEmptyWindow();
        carried->m_window.resize(m_window.size());
        m_files.engine().tabs().move(document, carried->m_id, 0);
        sync();
        carried->sync();
        carried->show();
    }

    ui::DragSource source;
    source.mimeTypes = {tabMimeType};
    source.data = [](const std::string &) { return std::string(); };
    source.actions = ui::MoveAction;
    source.attachedWindow = &carried->m_window;
    source.attachedOffset = {std::min(position.x, carried->m_window.size().width - 1), 20};
    source.context = carried;
    // Al terminar el gesto todo se vuelve a buscar por identificador.
    // onEnded distingue soltar en la nada, que deja la ventana, de cancelar.
    source.onEnded = [&files = m_files, from = m_id, to = carried->m_id, document, index](ui::DropAction action,
                                                                                          bool dropped) {
        MainWindow *moved = files.window(to);
        if (!moved)
            return;
        MainWindow *origin = files.window(from);
        // Cancelado: la pestaña vuelve a su sitio.
        if (action == ui::NoAction && !dropped && from != to && origin
            && files.engine().tabs().move(document, from, static_cast<std::size_t>(index))) {
            moved->sync();
            origin->sync();
            origin->selectDocument(document);
        }
        if (files.engine().tabs().tabs(to).empty()) {
            files.removeWindow(to);
        } else {
            moved->m_tabBar->cancelDetach();
            moved->m_window.activate();
        }
    };
    if (!m_tabBar->startDrag(std::move(source))) {
        m_tabBar->cancelDetach();
        carried->m_window.activate();
    }
}

void MainWindow::dragOut(const std::string &path, ui::View &source)
{
    const std::shared_ptr<editor::remote::Tree> tree = remoteTree();
    const editor::remote::Entry *entry = tree ? tree->entry(path) : nullptr;
    if (!entry)
        return;
    const auto local = m_files.startDrag(tree->browser()->another(), path, *entry, m_id);
    if (!local) {
        post([this] { report(tr("Dragging out is not available"), tr("Use “Download To…” instead.")); });
        return;
    }
    ui::DragSource drag;
    drag.mimeTypes = {"text/uri-list"};
    drag.data = [url = cutefish::base::url::fromLocalFile(*local)](const std::string &) { return url + "\r\n"; };
    drag.actions = ui::CopyAction;
    source.startDrag(std::move(drag));
}

void MainWindow::chooseFiles()
{
    if (m_chooser.isOpen())
        return;
    m_chooser.setMode(ui::FileChooser::Mode::OpenFiles);
    m_chooser.onAccepted = [this](const std::vector<std::string> &paths, const std::string &) {
        post([this, paths] { m_files.open(paths, *this); });
    };
    m_chooser.onRejected = {};
    m_chooser.open();
}

/// Los elementos, en este orden: espacios, separador, ancho 1 a 8, separador, adivinar,
/// separador y las dos conversiones; `checkIndentationMenu` cuenta con él.
void MainWindow::fillIndentationMenu(ui::Menu &menu)
{
    const auto change = [this](std::function<bool(editor::Document &)> action) {
        // Más tarde: el menú que lo lanza sigue abierto hasta que vuelve.
        post([this, action = std::move(action)] {
            editor::Document *document = m_files.engine().document(m_current);
            if (!document)
                return;
            const bool textChanged = action(*document);
            m_canvas->indentationChanged(textChanged);
        });
    };
    menu.addItem(tr("Indent Using Spaces"), [change] {
        change([](editor::Document &document) {
            auto next = document.indentation();
            next.insertSpaces = !next.insertSpaces;
            document.setIndentation(next);
            return false;
        });
    });
    menu.addSeparator();
    for (int width = editor::Document::minTabSize; width <= editor::Document::maxTabSize; ++width) {
        menu.addItem(i18n::format(tr("Tab Width: {width}"), {{"width", std::to_string(width)}}), [change, width] {
            change([width](editor::Document &document) {
                auto next = document.indentation();
                next.tabSize = width;
                document.setIndentation(next);
                return false;
            });
        });
    }
    menu.addSeparator();
    menu.addItem(tr("Guess Settings From Document"), [change] {
        change([](editor::Document &document) {
            document.detectIndentation();
            return false;
        });
    });
    menu.addSeparator();
    menu.addItem(tr("Convert Indentation to Spaces"),
                 [change] { change([](editor::Document &document) { return document.convertIndentation(true); }); });
    menu.addItem(tr("Convert Indentation to Tabs"),
                 [change] { change([](editor::Document &document) { return document.convertIndentation(false); }); });
}

void MainWindow::checkIndentationMenu(ui::Menu &menu)
{
    const editor::Document *document = m_files.engine().document(m_current);
    if (!document)
        return;
    const editor::Indentation &indentation = document->indentation();
    menu.setItemChecked(0, indentation.insertSpaces);
    for (int width = editor::Document::minTabSize; width <= editor::Document::maxTabSize; ++width)
        menu.setItemChecked(static_cast<std::size_t>(1 + width), indentation.tabSize == width);
}

void MainWindow::changeFormat(std::function<void(editor::Document &)> action)
{
    post([this, action = std::move(action)] {
        editor::Document *document = m_files.engine().document(m_current);
        if (!document)
            return;
        action(*document);
        // El lenguaje cambia el resaltado; el formato, la marca de modificado de la pestaña.
        m_canvas->indentationChanged(false);
        sync();
    });
}

void MainWindow::popUpLanguageMenu(ui::PointF position)
{
    const editor::Document *document = m_files.engine().document(m_current);
    if (!document)
        return;
    m_indentationMenu = std::make_unique<ui::Menu>();
    const std::pair<const char *, const char *> languages[] = {{"", tr("Plain Text")}, {"c", "C"}, {"cpp", "C++"}, {"html", "HTML"}, {"css", "CSS"},
                                                                           {"js", "JavaScript"}, {"json", "JSON"},
                                                                           {"php", "PHP"}};
    for (const auto &[id, name] : languages) {
        const std::string language = id;
        const std::size_t item = m_indentationMenu->addItem(
            name, [this, language] { changeFormat([language](editor::Document &d) { d.setLanguage(language); }); });
        m_indentationMenu->setItemChecked(item, document->language() == language);
    }
    m_indentationMenu->popup(&m_window, position);
}

void MainWindow::popUpLineEndingMenu(ui::PointF position)
{
    const editor::Document *document = m_files.engine().document(m_current);
    if (!document)
        return;
    m_indentationMenu = std::make_unique<ui::Menu>();
    const std::pair<editor::LineEnding, const char *> endings[] = {
        {editor::LineEnding::Lf, "Unix (LF)"}, {editor::LineEnding::Crlf, "Windows (CRLF)"},
        {editor::LineEnding::Cr, "Classic Mac (CR)"}};
    for (const auto &[lineEnding, name] : endings) {
        const editor::LineEnding chosen = lineEnding;
        const std::size_t item = m_indentationMenu->addItem(
            name, [this, chosen] { changeFormat([chosen](editor::Document &d) { d.setLineEnding(chosen); }); });
        m_indentationMenu->setItemChecked(item, document->file().lineEnding == chosen);
    }
    m_indentationMenu->popup(&m_window, position);
}

void MainWindow::popUpEncodingMenu(ui::PointF position)
{
    const editor::Document *document = m_files.engine().document(m_current);
    if (!document)
        return;
    m_indentationMenu = std::make_unique<ui::Menu>();
    ui::Menu *reopen = m_indentationMenu->addSubmenu(tr("Reopen with Encoding"));
    // Recargar con otra codificación descartaría lo tecleado: solo con el documento como está en el disco.
    const bool canReopen = !document->file().path.empty() && !document->modified();
    m_indentationMenu->setItemEnabled(0, canReopen);
    ui::Menu *save = m_indentationMenu->addSubmenu(tr("Save with Encoding"));
    for (const editor::TextCodec::EncodingInfo &info : editor::TextCodec::encodings()) {
        const std::string id(info.id);
        const bool current = document->file().encoding == id;
        const std::size_t reopenItem = reopen->addItem(tr(info.label.data()), [this, id] { reopenWithEncoding(id); });
        reopen->setItemChecked(reopenItem, current);
        const std::size_t saveItem = save->addItem(tr(info.label.data()), [this, id] {
            changeFormat([id](editor::Document &d) { d.setEncoding(id); });
        });
        save->setItemChecked(saveItem, current);
    }
    m_indentationMenu->addSeparator();
    const bool bom = document->file().bom;
    const std::size_t item = m_indentationMenu->addItem(
        tr("Byte Order Mark (BOM)"), [this, bom] { changeFormat([bom](editor::Document &d) { d.setBom(!bom); }); });
    m_indentationMenu->setItemEnabled(item, editor::TextCodec::supportsBom(document->file().encoding));
    m_indentationMenu->setItemChecked(item, bom);
    m_indentationMenu->popup(&m_window, position);
}

void MainWindow::reopenWithEncoding(const std::string &encoding)
{
    // Más tarde: el menú que lo lanza sigue abierto hasta que vuelve.
    post([this, encoding] {
        const editor::DocumentId id = m_current;
        std::error_code ec;
        if (!m_files.engine().reopen(id, encoding, ec)) {
            report(tr("Could not reopen with another encoding"), errorText(ec));
            return;
        }
        m_canvas->indentationChanged(true);
        sync();
    });
}

bool MainWindow::reloadFromDisk(editor::DocumentId id)
{
    std::error_code ec;
    if (!m_files.engine().reload(id, ec)) {
        report(tr("Could not reload the file"), errorText(ec));
        return false;
    }
    if (id == m_current)
        m_canvas->indentationChanged(true);
    sync();
    return true;
}

void MainWindow::updateStatus()
{
    const editor::Document *document = m_files.engine().document(m_current);
    if (!document)
        return;
    const auto &selections = document->selections();
    const editor::TextPosition cursor = selections.items[selections.primary].cursor;
    StatusBar::State state;
    state.line = cursor.line + 1;
    state.column = document->visualColumn(cursor);
    const editor::TextRange range = document->primaryRange();
    if (!(range.start == range.end))
        state.selected = static_cast<long long>(editor::Unicode::utf16Length(document->buffer().text(range)));
    state.zoomPercent = static_cast<int>(std::lround(m_canvas->zoom() * 100));
    const std::string width = std::to_string(document->indentation().tabSize);
    state.indentation = i18n::format(document->indentation().insertSpaces ? tr("Spaces: {width}") : tr("Tab Width: {width}"), {{"width", width}});
    const std::string language(document->language());
    state.language = language == "cpp"    ? "C++"
                     : language == "c"    ? "C"
                     : language == "html" ? "HTML"
                     : language == "css"  ? "CSS"
                     : language == "js"   ? "JavaScript"
                     : language == "json" ? "JSON"
                     : language == "php"  ? "PHP"
                                          : tr("Plain Text");
    switch (document->file().lineEnding) {
    case editor::LineEnding::Lf: state.lineEnding = "LF"; break;
    case editor::LineEnding::Crlf: state.lineEnding = "CRLF"; break;
    case editor::LineEnding::Cr: state.lineEnding = "CR"; break;
    }
    std::string encoding = document->file().encoding;
    for (const editor::TextCodec::EncodingInfo &info : editor::TextCodec::encodings()) {
        if (info.id == document->file().encoding)
            encoding = std::string(info.shortName);
    }
    state.encoding = encoding + (document->file().bom ? " BOM" : "");
    m_status->setState(state);
}

/// La preferencia es de todas las ventanas; las otras lo notan al pintarse.
void MainWindow::toggleLineNumbers()
{
    LineGutter::setShown(!LineGutter::isShown());
    m_canvas->gutterChanged();
}

void MainWindow::toggleSidebar()
{
    m_sidebar->setVisible(!m_sidebar->isVisible());
    m_frame->requestLayout();
    placeTransfer();
}

void MainWindow::setTransfer(const std::optional<TransferProgress> &progress)
{
    m_transfer = progress;
    placeTransfer();
}

void MainWindow::placeTransfer()
{
    const bool inSidebar = m_sidebar->isVisible();
    m_sidebar->setTransfer(inSidebar ? m_transfer : std::nullopt);
    m_status->setTransfer(inSidebar ? std::nullopt : m_transfer);
}

void MainWindow::chooseFolder()
{
    if (m_chooser.isOpen())
        return;
    m_chooser.setMode(ui::FileChooser::Mode::OpenFolder);
    m_chooser.onAccepted = [this](const std::vector<std::string> &paths, const std::string &) {
        post([this, paths] {
            for (const std::string &path : paths)
                addFolder(path);
        });
    };
    m_chooser.onRejected = {};
    m_chooser.open();
}

void MainWindow::chooseForUpload(const std::string &title,
                                 std::function<void(const std::vector<std::string> &)> answer)
{
    if (m_chooser.isOpen())
        return;
    m_chooser.setMode(ui::FileChooser::Mode::OpenFiles);
    m_chooser.setTitle(title);
    m_chooser.setAcceptLabel(tr("Upload"));
    m_chooser.onAccepted = [this, answer](const std::vector<std::string> &paths, const std::string &) {
        post([this, answer, paths] {
            resetChooser();
            answer(paths);
        });
    };
    m_chooser.onRejected = [this] { post([this] { resetChooser(); }); };
    m_chooser.open();
}

void MainWindow::chooseFolderForUpload(const std::string &title, std::function<void(const std::string &)> answer)
{
    if (m_chooser.isOpen())
        return;
    m_chooser.setMode(ui::FileChooser::Mode::OpenFolder);
    m_chooser.setTitle(title);
    m_chooser.setAcceptLabel(tr("Upload"));
    m_chooser.onAccepted = [this, answer](const std::vector<std::string> &paths, const std::string &) {
        post([this, answer, path = paths.empty() ? std::string() : paths.front()] {
            resetChooser();
            if (!path.empty())
                answer(path);
        });
    };
    m_chooser.onRejected = [this] { post([this] { resetChooser(); }); };
    m_chooser.open();
}

void MainWindow::chooseDownloadFolder(const std::string &title, std::function<void(const std::string &)> answer)
{
    if (m_chooser.isOpen())
        return;
    m_chooser.setMode(ui::FileChooser::Mode::OpenFolder);
    m_chooser.setTitle(title);
    m_chooser.setAcceptLabel(tr("Download"));
    for (const editor::TreeRow &row : m_workspace.rows()) {
        if (row.directory && row.depth == 0) {
            m_chooser.setCurrentFolder(row.path.string());
            break;
        }
    }
    m_chooser.onAccepted = [this, answer](const std::vector<std::string> &paths, const std::string &) {
        post([this, answer, path = paths.empty() ? std::string() : paths.front()] {
            resetChooser();
            if (!path.empty())
                answer(path);
        });
    };
    m_chooser.onRejected = [this] { post([this] { resetChooser(); }); };
    m_chooser.open();
}

/// El selector es el mismo para todo: los demás usos cuentan con sus textos de fábrica.
void MainWindow::resetChooser()
{
    m_chooser.setTitle({});
    m_chooser.setAcceptLabel({});
    m_chooser.setCurrentFolder({});
}

void MainWindow::refreshRemoteFolder(const std::string &folder)
{
    m_sidebar->refreshRemote(folder);
}

void MainWindow::askRemoteName(const std::string &title, const std::string &value, std::size_t selected,
                               const std::string &accept, const std::string &error,
                               std::function<void(const std::string &)> done)
{
    m_remote->askName(title, value, selected, accept, error, std::move(done));
}

void MainWindow::selectRemote(const std::string &path)
{
    m_sidebar->selectRemote(path);
}

void MainWindow::refreshLocalFolder(const std::string &folder)
{
    m_sidebar->refreshPath(folder);
}

void MainWindow::addFolder(const std::string &path)
{
    if (!m_sidebar->isVisible())
        toggleSidebar();
    m_sidebar->addRoot(path);
}

void MainWindow::chooseSavePath(const std::string &suggested, std::function<void(const std::string &)> answer)
{
    if (m_chooser.isOpen()) {
        answer({});
        return;
    }
    m_chooser.setMode(ui::FileChooser::Mode::SaveFile);
    m_chooser.setCurrentFile(suggested);
    m_chooser.onAccepted = [this, answer](const std::vector<std::string> &paths, const std::string &) {
        post([answer, path = paths.empty() ? std::string() : paths.front()] { answer(path); });
    };
    m_chooser.onRejected = [this, answer] { post([answer] { answer({}); }); };
    m_chooser.open();
}

void MainWindow::ask(const std::string &title, const std::string &text, std::vector<std::string> buttons,
                     std::function<void(int)> answer, const std::string &check)
{
    // Una pregunta a la vez: la segunda se da por cancelada.
    if (m_dialog) {
        m_dialog->window()->activate();
        answer(-1);
        return;
    }
    m_answer = std::move(answer);
    m_dialog = std::make_unique<ui::DialogWindow>(&m_window, title, 440);
    auto content = std::make_unique<ui::Column>();
    content->setSpacing(16);
    auto *label = content->addChild<ui::Label>(text);
    label->setLayoutHints({.fillWidth = true});
    label->setWrap(true);
    m_dialogCheck = check.empty() ? nullptr : content->addChild<ui::CheckBox>(check);
    auto *row = content->addChild<ui::Row>();
    row->setSpacing(8);
    row->setLayoutHints({.fillWidth = true});
    row->addStretch();
    for (int i = 0; i < static_cast<int>(buttons.size()); ++i) {
        auto *button = row->addChild<ui::DialogButton>(buttons[i], i + 1 == static_cast<int>(buttons.size()));
        button->onClicked = [this, i] { answerDialog(i); };
        m_dialogAccept = button;
    }
    m_dialogText = label;
    m_dialog->setContentView(std::move(content));
    m_dialog->onClosed = [this] { answerDialog(-1); };
    m_dialog->window()->addShortcut(ui::NoModifier, ui::key::Escape, [this] { answerDialog(-1); });
    m_dialog->show();
}

void MainWindow::updateDialog(const std::string &text, bool ready)
{
    if (!m_dialog || !m_dialogText)
        return;
    m_dialogText->setText(text);
    m_dialogAccept->setEnabled(ready);
}

void MainWindow::answerDialog(int choice)
{
    if (!m_answer)
        return;
    // Sin destruir el diálogo desde su propio botón.
    post([this, choice, answer = std::exchange(m_answer, nullptr)] {
        const bool checked = m_dialogCheck && m_dialogCheck->isChecked();
        m_dialogCheck = nullptr;
        m_dialog.reset();
        // Antes que la respuesta: si esta quiere preguntar otra cosa, se cancela y el aviso se ve.
        if (!m_waiting.empty()) {
            auto next = std::move(m_waiting.front());
            m_waiting.erase(m_waiting.begin());
            next();
        }
        m_dialogChecked = checked;
        answer(choice);
    });
}

void MainWindow::whenNoDialog(std::function<void()> task)
{
    if (m_dialog)
        m_waiting.push_back(std::move(task));
    else
        task();
}

void MainWindow::report(const std::string &title, const std::string &text)
{
    ask(title, text, {tr("OK")}, [](int) {});
}
