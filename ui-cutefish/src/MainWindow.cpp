#include "MainWindow.h"

#include "FileActions.h"
#include "FindBar.h"
#include "ProjectSidebar.h"
#include "base/event_loop.h"
#include "base/url.h"
#include "editor/Document.hpp"
#include "editor/Version.hpp"
#include "ui/button.h"
#include "ui/drag.h"
#include "ui/event.h"
#include "ui/keys.h"
#include "ui/file_drop_area.h"
#include "ui/label.h"
#include "ui/layout.h"
#include "ui/scroll_view.h"
#include "ui/window_header.h"

#include <algorithm>
#include <filesystem>
#include <utility>

namespace {

constexpr const char *tabMimeType = "application/x-code-editor-tab";

}

/// La barra lateral y el editor, uno al lado del otro.
class MainWindow::Body : public ui::View {
public:
    ProjectSidebar *sidebar = nullptr;
    ui::Column *editor = nullptr;

protected:
    void layout() override
    {
        const double width = geometry().width;
        const double height = geometry().height;
        // En ventanas estrechas la barra cede sitio al texto.
        const double side = sidebar->isVisible() ? std::min(220.0, width * 0.4) : 0;
        sidebar->setGeometry({0, 0, side, height});
        editor->setGeometry({side, 0, std::max(0.0, width - side), height});
    }
};

/// La barra de pestañas y el «+». También recibe la pestaña de otra ventana.
class MainWindow::Header : public ui::View {
public:
    explicit Header(MainWindow &owner)
        : m_owner(owner)
    {
        tabBar = addChild<ui::WindowTabBar>();
        tabBar->setName("editor:tabs");
        m_newTab = addChild<ui::Button>("+");
        m_newTab->setName("editor:newTab");
        m_newTab->onClicked = [this] { m_owner.m_files.newTab(m_owner); };
        m_project = addChild<ui::Button>("Proyecto");
        m_project->setName("editor:toggleSidebar");
        m_project->onClicked = [this] { m_owner.toggleSidebar(); };
    }

    ui::WindowTabBar *tabBar;

protected:
    void layout() override
    {
        const double width = geometry().width;
        const double height = geometry().height;
        const double bar = tabBar->sizeHint().height;
        const double project = m_project->sizeHint().width;
        m_project->setGeometry({0, (height - bar) / 2, project, bar});
        tabBar->setGeometry({project + 6, (height - bar) / 2, std::max(0.0, width - project - 86), bar});
        m_newTab->setGeometry({std::max(0.0, width - 74), (height - bar) / 2, 32, bar});
    }

    bool canDrop(const ui::DropOffer &offer) const override
    {
        const ui::DragSource *source = offer.localSource();
        return source && offer.hasMimeType(tabMimeType) && source->context && source->context != &m_owner;
    }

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
        const ui::DragSource *source = event.offer ? event.offer->localSource() : nullptr;
        if (!source)
            return ui::NoAction;
        const int index = tabBar->incomingIndex();
        m_incoming = false;
        tabBar->endIncoming(true);
        auto *from = static_cast<MainWindow *>(const_cast<void *>(source->context));
        const editor::DocumentId id = from->currentDocument();
        const std::size_t at = index < 0 ? m_owner.m_tabs.size() : static_cast<std::size_t>(index);
        if (!m_owner.m_files.engine().tabs().move(id, m_owner.m_id, at))
            return ui::NoAction;
        from->sync();
        m_owner.sync();
        m_owner.selectDocument(id);
        m_owner.m_window.activate();
        return ui::MoveAction;
    }

private:
    MainWindow &m_owner;
    ui::Button *m_newTab;
    ui::Button *m_project;
    bool m_incoming = false;
};

MainWindow::MainWindow(FileActions &files, editor::WindowId id)
    : m_files(files)
    , m_id(id)
{
    m_window.setMinimumSize({320, 200});
    m_window.resize({640, 428});

    auto root = std::make_unique<ui::FileDropArea>();
    root->onDropped = [this](const std::vector<std::string> &urls) {
        std::vector<std::string> paths;
        for (const std::string &url : urls) {
            if (const auto path = cutefish::base::url::toLocalFile(url))
                paths.push_back(*path);
        }
        m_files.open(paths, *this);
    };

    auto *column = root->addChild<ui::Column>();
    auto *windowHeader = column->addChild<ui::WindowHeader>();
    windowHeader->setLayoutHints({.fillWidth = true});
    auto *header = windowHeader->setContent<Header>(*this);
    m_tabBar = header->tabBar;

    m_body = column->addChild<Body>();
    m_body->setLayoutHints({.fillWidth = true, .fillHeight = true});
    m_sidebar = m_body->addChild<ProjectSidebar>(m_workspace);
    m_body->sidebar = m_sidebar;
    m_sidebar->setVisible(false);
    m_sidebar->onAddFolder = [this] { chooseFolder(); };
    m_sidebar->onOpenFile = [this](const std::string &path) {
        // Más tarde: abrir puede cambiar la ventana desde la que se pulsa.
        post([this, path] { m_files.open({path}, *this); });
    };
    m_sidebar->onError = [this](const std::string &message) { report("No se pudo agregar la carpeta", message); };
    auto *editing = m_body->addChild<ui::Column>();
    m_body->editor = editing;

    auto *scroll = editing->addChild<ui::ScrollView>();
    scroll->setLayoutHints({.fillWidth = true, .fillHeight = true});
    scroll->setScrollDirections(true, true);
    m_canvas = scroll->setContent<CodeCanvas>(m_files.engine(), *scroll, m_files.scrollPositions());
    m_canvas->setLayoutHints({.fillWidth = true, .fillHeight = true});
    // Marca la pestaña como modificada y pone al día el título.
    m_canvas->onChange = [this] { sync(); };
    m_findBar = editing->addChild<FindBar>(m_files.engine(), *m_canvas);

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
        if (m_tabs.size() < 2 && m_files.windows().size() < 2) {
            m_tabBar->cancelDetach();
            m_window.startMove();
            return;
        }
        // Más tarde, por la misma razón que al cerrar.
        post([this, index, position] { detachTab(index, position); });
    };

    m_window.onCloseRequested = [this] { m_files.closeWindow(m_id); };

    const auto shortcut = [this](uint32_t modifiers, uint32_t key, std::function<void()> action) {
        // Más tarde: la acción puede destruir esta ventana.
        m_window.addShortcut(modifiers, key, [this, action = std::move(action)] { post(action); });
    };
    shortcut(ui::ControlModifier, 'b', [this] { toggleSidebar(); });
    shortcut(ui::ControlModifier | ui::ShiftModifier, 'o', [this] { chooseFolder(); });
    shortcut(ui::ControlModifier, 'f', [this] { m_findBar->open(); });
    shortcut(ui::ControlModifier, 't', [this] { m_files.newTab(*this); });
    shortcut(ui::ControlModifier, 'n', [this] { m_files.newWindow().show(); });
    shortcut(ui::ControlModifier, 'o', [this] { chooseFiles(); });
    shortcut(ui::ControlModifier, 's', [this] { m_files.save(m_current); });
    shortcut(ui::ControlModifier | ui::ShiftModifier, 's', [this] { m_files.saveAs(m_current); });
    shortcut(ui::ControlModifier, 'w', [this] { requestClose(m_current); });
    shortcut(ui::ControlModifier, 'q', [this] { m_files.quit(); });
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

std::string MainWindow::title(editor::DocumentId id) const
{
    const editor::Document *document = m_files.engine().document(id);
    if (!document || document->file().path.empty())
        return "Sin título";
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
    m_window.setTitle(title(id) + " — " + EDITOR_DISPLAY_NAME + " " + editor::version::display());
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

void MainWindow::toggleSidebar()
{
    m_sidebar->setVisible(!m_sidebar->isVisible());
    m_body->requestLayout();
}

void MainWindow::chooseFolder()
{
    if (m_chooser.isOpen())
        return;
    m_chooser.setMode(ui::FileChooser::Mode::OpenFolder);
    m_chooser.onAccepted = [this](const std::vector<std::string> &paths, const std::string &) {
        post([this, paths] {
            if (!m_sidebar->isVisible())
                toggleSidebar();
            for (const std::string &path : paths)
                m_sidebar->addRoot(path);
        });
    };
    m_chooser.onRejected = {};
    m_chooser.open();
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
                     std::function<void(int)> answer)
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
    auto *row = content->addChild<ui::Row>();
    row->setSpacing(8);
    row->setLayoutHints({.fillWidth = true});
    row->addStretch();
    for (int i = 0; i < static_cast<int>(buttons.size()); ++i) {
        auto *button = row->addChild<ui::DialogButton>(buttons[i], i + 1 == static_cast<int>(buttons.size()));
        button->onClicked = [this, i] { answerDialog(i); };
    }
    m_dialog->setContentView(std::move(content));
    m_dialog->onClosed = [this] { answerDialog(-1); };
    m_dialog->window()->addShortcut(ui::NoModifier, ui::key::Escape, [this] { answerDialog(-1); });
    m_dialog->show();
}

void MainWindow::answerDialog(int choice)
{
    if (!m_answer)
        return;
    // Sin destruir el diálogo desde su propio botón.
    post([this, choice, answer = std::exchange(m_answer, nullptr)] {
        m_dialog.reset();
        answer(choice);
    });
}

void MainWindow::report(const std::string &title, const std::string &text)
{
    ask(title, text, {"Aceptar"}, [](int) {});
}
