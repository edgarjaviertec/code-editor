#include "ServerPalette.h"

#include "ContentFilters.h"
#include "RemoteStore.h"
#include "SearchArea.h"
#include "ServersDialog.h"

#include "base/event_loop.h"
#include "base/i18n.h"
#include "ui/button.h"
#include "ui/check_box.h"
#include "ui/color_provider.h"
#include "ui/dialog_window.h"
#include "ui/event.h"
#include "ui/icon.h"
#include "ui/keys.h"
#include "ui/label.h"
#include "ui/list_view.h"
#include "ui/painter.h"
#include "ui/path.h"
#include "EditorTheme.h"
#include "ui/theme.h"
#include "ui/window.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <utility>
#include <vector>

namespace ui = cutefish::ui;
namespace remote = editor::remote;
namespace i18n = cutefish::i18n;
using i18n::tr;

namespace {

constexpr double kListWidth = 600;
constexpr double kDialogWidth = 340;
constexpr double kMargin = 16;
constexpr double kRow = 28;
constexpr double kServerRow = 26;
constexpr double kButton = 80;
constexpr std::size_t kVisibleRows = 6;

std::string lower(std::string text)
{
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

}

std::string remoteCause(remote::Error error, const std::string &detail, bool connected)
{
    using remote::Error;
    if (error == Error::ChangedHost)
        return tr("The server key is not the accepted one");
    if (error == Error::Certificate)
        return tr("The server certificate is not valid");
    if (error == Error::Network)
        return tr("The server was not found or does not respond");
    if (error == Error::Encryption)
        return tr("The server does not accept encryption");
    if (error == Error::NotFound && connected)
        return tr("The folder does not exist");
    if (error == Error::Denied && connected)
        return tr("No permission to open the folder");
    return i18n::format(tr("Could not connect: {detail}"), {{"detail", detail}});
}

std::unique_ptr<ui::ConfirmDialog> askChangedKey(ui::Window *over, const remote::Profile &profile,
                                                 const std::string &offered)
{
    auto question = std::make_unique<ui::ConfirmDialog>(
        over, i18n::format(tr("The key of “{server}” changed"), {{"server", profile.host}}),
        i18n::format(tr("The hosting may have reinstalled the server, or someone may be impersonating it. Accept it only if your hosting confirms the change.\n\nBefore:\n{before}\n\nNow:\n{now}"),
                     {{"before", profile.fingerprint}, {"now", offered}}));
    question->setConfirmText(tr("Accept the New One"));
    question->setCancelText(tr("Cancel"));
    // Con esto el foco nace en Cancelar.
    question->setDestructive(true);
    return question;
}

void showKeepingByDefault(ui::ConfirmDialog &question)
{
    question.show();
    ui::Window *window = question.window();
    // El diálogo acepta con Intro aunque el foco esté en Cancelar y no deja cambiarlo: se quitan sus dos atajos,
    // que añade justo antes de este, y se ponen otros que cancelan.
    const int probe = window->addShortcut(ui::NoModifier, 0, [] {});
    window->removeShortcut(probe);
    window->removeShortcut(probe - 1);
    window->removeShortcut(probe - 2);
    for (const uint32_t key : {ui::key::Return, ui::key::KeypadEnter}) {
        window->addShortcut(ui::NoModifier, key, [window] {
            if (window->onCloseRequested)
                window->onCloseRequested();
        });
    }
}

/// El contenido del panel: opaco y con filo, como la paleta de archivos.
class ServerPalette::Panel : public ui::View {
public:
    virtual ui::SizeF panelSize() const = 0;
    /// Ya en su ventana: el foco y los globos la necesitan.
    virtual void shown() {}

    bool acceptsPointer() const override { return true; }
    bool acceptsFocus() const override { return true; }

protected:
    void paint(ui::Painter &painter) override
    {
        const ui::Theme &theme = ui::Theme::current();
        painter.drawRoundedRect(localRect(), {theme.mediumRadius * 1.5, 0, ui::Corners::Circular},
                                theme.background, 1, ui::color(ui::ColorId::HeaderSeparator));
    }
};

/// Los servidores y, como una fila más, «Administrar servidores».
class ServerPalette::List final : public ServerPalette::Panel {
public:
    /// Una fila: icono, nombre y «Conectado»; a la derecha, el servidor.
    class Row final : public ui::View {
    public:
        explicit Row(List &list)
            : m_list(list)
        {
            m_icon = addChild<ui::Icon>("editor-server", 14);
            m_name = addChild<ui::Label>();
            m_name->setElide(ui::Label::Elide::Right);
            m_state = addChild<ui::Label>(tr("Connected"));
            m_state->setFontSize(11);
            m_host = addChild<ui::Label>();
            m_host->setElide(ui::Label::Elide::Middle);
            m_host->setTextAlignment(ui::Label::TextAlignment::Right);
        }

        void bind(std::size_t index)
        {
            m_index = index;
            const remote::Profile *profile = m_list.at(index);
            m_name->setText(profile ? profile->name : std::string(tr("Manage Servers")));
            m_host->setText(profile ? profile->host : std::string());
            m_icon->setVisible(profile != nullptr);
            m_state->setVisible(profile && RemoteStore::shared().connections.windowOf(profile->id).has_value());
            const bool selected = index == m_list.m_selected;
            const ui::Theme &theme = ui::Theme::current();
            const ui::Color secondary = selected ? theme.text.withAlpha(0.7) : theme.disabledText;
            m_name->setColor(theme.text);
            m_state->setColor(secondary);
            m_host->setColor(secondary);
            m_icon->setColor(secondary);
            requestLayout();
            requestPaint();
        }

        bool acceptsPointer() const override { return true; }

    protected:
        void layout() override
        {
            const double width = geometry().width, height = geometry().height;
            const auto middle = [height](double item) { return std::round((height - item) / 2); };
            const double text = m_name->sizeHint().height;
            const double left = m_icon->isVisible() ? 32 : 11;
            const double host = m_icon->isVisible() ? std::min(std::ceil(m_host->sizeHint().width) + 2, width * 0.45) : 0;
            const double state = m_state->isVisible() ? std::ceil(m_state->sizeHint().width) + 2 : 0;
            const double room = std::max(0.0, width - 11 - host - 8 - left - (state > 0 ? state + 8 : 0));
            const double name = std::min(std::ceil(m_name->sizeHint().width) + 2, room);
            m_icon->setGeometry({11, middle(14), 14, 14});
            m_name->setGeometry({left, middle(text), name, text});
            const double small = m_state->sizeHint().height;
            m_state->setGeometry({left + name + 8, middle(small), state, small});
            m_host->setGeometry({width - 11 - host, middle(text), host, text});
        }
        void paint(ui::Painter &painter) override
        {
            if (m_index == m_list.m_selected)
                painter.drawRoundedRect(localRect(), {ui::Theme::current().mediumRadius, 0, ui::Corners::Circular},
                                        EditorTheme::current().chosenRow);
        }
        void pointerPress(const ui::PointerEvent &) override {}
        void pointerRelease(const ui::PointerEvent &event) override
        {
            if (localRect().contains(event.position))
                m_list.accept(m_index);
        }

    private:
        List &m_list;
        std::size_t m_index = 0;
        ui::Icon *m_icon;
        ui::Label *m_name, *m_state, *m_host;
    };

    List()
    {
        registerEditorGlyphs();
        registerServerGlyphs();
        m_search = addChild<FilterField>(tr("Go to Server"));
        m_search->setEditorName("editor:serverQuery");
        m_search->addClear();
        m_search->onTextChanged = [this] { filter(); };
        m_search->onKey = [this](const ui::KeyEvent &event) { return key(event); };
        m_list = addChild<ui::ListView>();
        m_list->setName("editor:serverChoices");
        m_list->setRowHeight(kServerRow);
        m_list->createItem = [this]() -> std::unique_ptr<ui::View> { return std::make_unique<Row>(*this); };
        m_list->bindItem = [](ui::View *item, std::size_t row) { static_cast<Row *>(item)->bind(row); };
        m_profiles = RemoteStore::shared().profiles.profiles();
        std::sort(m_profiles.begin(), m_profiles.end(), [](const remote::Profile &a, const remote::Profile &b) {
            return lower(a.name) < lower(b.name);
        });
        filter();
    }

    std::function<void(remote::Profile)> onPick;
    std::function<void()> onManage;

    ui::SizeF panelSize() const override
    {
        // Del campo a la primera fila, 6; bajo la última, 8.
        const double rows = static_cast<double>(std::min(m_shown.size() + 1, kVisibleRows));
        return {kListWidth, 8 + kRow + 6 + rows * kServerRow + 8};
    }
    void shown() override { m_search->focus(); }

    std::function<void()> onResize;

protected:
    void layout() override
    {
        const double width = geometry().width - 16;
        m_search->setGeometry({8, 8, width, kRow});
        m_list->setGeometry({8, 8 + kRow + 6, width, std::max(0.0, geometry().height - 8 - kRow - 6 - 8)});
    }

private:
    const remote::Profile *at(std::size_t row) const { return row < m_shown.size() ? &m_shown[row] : nullptr; }

    void filter()
    {
        const std::string text = lower(m_search->text());
        m_shown.clear();
        for (const remote::Profile &profile : m_profiles) {
            if (text.empty() || lower(profile.name).find(text) != std::string::npos
                || lower(profile.host).find(text) != std::string::npos)
                m_shown.push_back(profile);
        }
        m_selected = 0;
        m_list->setRowCount(m_shown.size() + 1);
        m_list->reload();
        if (onResize)
            onResize();
    }

    bool key(const ui::KeyEvent &event)
    {
        if (event.key == ui::key::Return) {
            accept(m_selected);
            return true;
        }
        if (event.key != ui::key::Up && event.key != ui::key::Down)
            return false;
        if (event.key == ui::key::Down && m_selected < m_shown.size())
            ++m_selected;
        else if (event.key == ui::key::Up && m_selected > 0)
            --m_selected;
        m_list->reload();
        m_list->scrollToRow(m_selected);
        return true;
    }

    void accept(std::size_t row)
    {
        if (const remote::Profile *profile = at(row))
            onPick(*profile);
        else
            onManage();
    }

    FilterField *m_search;
    ui::ListView *m_list;
    std::vector<remote::Profile> m_profiles, m_shown;
    std::size_t m_selected = 0;
};

/// Con las medidas de «Ir a línea», y la casilla para recordarla.
class ServerPalette::Password final : public ServerPalette::Panel {
public:
    Password(const std::string &name, bool remember, std::string error)
        : m_error(std::move(error))
    {
        registerEditorGlyphs();
        m_title = addChild<ui::Label>(i18n::format(tr("Password for “{name}”"), {{"name", name}}));
        m_title->setWeight(700);
        m_title->setElide(ui::Label::Elide::Right);
        m_caption = addChild<ui::Label>(tr("Password"));
        m_field = addChild<FilterField>();
        m_field->setEditorName("editor:serverAskPassword");
        m_field->setPassword();
        m_field->onTextChanged = [this] { m_field->setError({}); };
        m_field->onKey = [this](const ui::KeyEvent &event) {
            if (event.key != ui::key::Return)
                return false;
            accept();
            return true;
        };
        m_remember = addChild<ui::CheckBox>(tr("Remember password"));
        m_remember->setChecked(remember);
        m_cancel = addChild<ui::Button>(tr("Cancel"));
        m_cancel->onClicked = [this] { onCancel(); };
        m_accept = addChild<ui::Button>(tr("Connect"));
        m_accept->setName("editor:serverConnect");
        m_accept->onClicked = [this] { accept(); };
    }

    std::function<void(std::string, bool)> onAccept;
    std::function<void()> onCancel;

    ui::SizeF panelSize() const override { return {kDialogWidth, 140}; }
    void shown() override
    {
        m_field->focus();
        if (!m_error.empty())
            m_field->setError(m_error);
    }

protected:
    void layout() override
    {
        const double width = geometry().width;
        const ui::SizeF title = m_title->sizeHint();
        m_title->setGeometry({kMargin, 14, width - 2 * kMargin, title.height});
        const ui::SizeF caption = m_caption->sizeHint();
        m_caption->setGeometry({kMargin, 42 + std::round((kRow - caption.height) / 2), caption.width,
                                caption.height});
        const double left = kMargin + caption.width + 8;
        m_field->setGeometry({left, 42, width - kMargin - left, kRow});
        const double box = m_remember->sizeHint().height;
        m_remember->setGeometry({left, 80 - std::round((box - 14) / 2), width - kMargin - left, box});
        double right = width - 10;
        for (ui::Button *button : {m_accept, m_cancel}) {
            right -= kButton;
            button->setGeometry({right, geometry().height - 8 - kRow, kButton, kRow});
            right -= 6;
        }
    }

private:
    void accept() { onAccept(m_field->text(), m_remember->isChecked()); }

    std::string m_error;
    ui::Label *m_title, *m_caption;
    FilterField *m_field;
    ui::CheckBox *m_remember;
    ui::Button *m_cancel, *m_accept;
};

class ServerPalette::Name final : public ServerPalette::Panel {
public:
    Name(const std::string &title, const std::string &value, std::size_t selected, const std::string &accept,
         std::string error)
        : m_selected(selected), m_error(std::move(error))
    {
        registerEditorGlyphs();
        m_title = addChild<ui::Label>(title);
        m_title->setWeight(700);
        m_title->setElide(ui::Label::Elide::Middle);
        m_caption = addChild<ui::Label>(tr("Name"));
        m_field = addChild<FilterField>();
        m_field->setEditorName("editor:serverAskName");
        m_field->setText(value);
        m_field->onTextChanged = [this] { m_field->setError({}); };
        m_field->onKey = [this](const ui::KeyEvent &event) {
            if (event.key != ui::key::Return)
                return false;
            submit();
            return true;
        };
        m_cancel = addChild<ui::Button>(tr("Cancel"));
        m_cancel->onClicked = [this] { onCancel(); };
        m_accept = addChild<ui::Button>(accept);
        m_accept->onClicked = [this] { submit(); };
    }

    std::function<void(std::string)> onAccept;
    std::function<void()> onCancel;

    ui::SizeF panelSize() const override { return {kDialogWidth, 114}; }
    void shown() override
    {
        m_field->focus();
        m_field->select(0, m_selected);
        if (!m_error.empty())
            m_field->setError(m_error);
    }

protected:
    void layout() override
    {
        const double width = geometry().width;
        const ui::SizeF title = m_title->sizeHint();
        m_title->setGeometry({kMargin, 14, width - 2 * kMargin, title.height});
        const ui::SizeF caption = m_caption->sizeHint();
        m_caption->setGeometry({kMargin, 42 + std::round((kRow - caption.height) / 2), caption.width,
                                caption.height});
        const double left = kMargin + caption.width + 8;
        m_field->setGeometry({left, 42, width - kMargin - left, kRow});
        double right = width - 10;
        for (ui::Button *button : {m_accept, m_cancel}) {
            right -= kButton;
            button->setGeometry({right, geometry().height - 8 - kRow, kButton, kRow});
            right -= 6;
        }
    }

private:
    void submit()
    {
        if (!remote::validName(m_field->text()))
            return m_field->setError(tr("That name is not valid"));
        onAccept(m_field->text());
    }

    std::size_t m_selected;
    std::string m_error;
    ui::Label *m_title, *m_caption;
    FilterField *m_field;
    ui::Button *m_cancel, *m_accept;
};

/// Sin botones: un indicador y a quién se conecta, con 16 alrededor.
class ServerPalette::Connecting final : public ServerPalette::Panel {
public:
    explicit Connecting(const std::string &name)
    {
        m_spinner = addChild<Spinner>();
        m_spinner->setActive(true);
        m_label = addChild<ui::Label>(i18n::format(tr("Connecting to “{name}”…"), {{"name", name}}));
        m_label->setElide(ui::Label::Elide::Right);
    }

    ui::SizeF panelSize() const override
    {
        const double text = std::min(std::ceil(m_label->sizeHint().width) + 1, 400.0);
        return {kMargin + Spinner::kSize + 8 + text + kMargin, 2 * kMargin + Spinner::kSize};
    }
    void shown() override { setFocus(); }

protected:
    void layout() override
    {
        const double text = m_label->sizeHint().height;
        const double left = kMargin + Spinner::kSize + 8;
        m_spinner->setGeometry({kMargin, kMargin, Spinner::kSize, Spinner::kSize});
        m_label->setGeometry({left, std::round((geometry().height - text) / 2), geometry().width - left - kMargin,
                              text});
    }

private:
    Spinner *m_spinner;
    ui::Label *m_label;
};

ServerPalette::ServerPalette(ui::Window &parent, remote::Connections::Window window)
    : m_parent(parent)
    , m_window(window)
{
}

ServerPalette::~ServerPalette()
{
    *m_alive = false;
    if (m_stop)
        m_stop->store(true);
    if (m_popup)
        m_popup->hide();
    // La de la sesión o la del intento en marcha.
    if (m_tree || m_stop)
        RemoteStore::shared().connections.release(m_window);
}

/// Más tarde: quien lo pide está atendiendo un evento del panel.
void ServerPalette::later(std::function<void()> task)
{
    cutefish::base::EventLoop::current()->post([alive = m_alive, task = std::move(task)] {
        if (*alive)
            task();
    });
}

/// Una ventana hija, como la de la paleta: el compositor la centra sobre el editor.
void ServerPalette::open(std::unique_ptr<Panel> panel, bool modal)
{
    close();
    Panel *view = panel.get();
    const ui::SizeF size = view->panelSize();
    m_popup = std::make_shared<ui::Window>();
    m_popup->setTitle(EDITOR_DISPLAY_NAME);
    m_popup->setTransientParent(&m_parent, modal);
    m_popup->setSkipTaskbar(true);
    m_popup->setUserResizable(false);
    m_popup->setBackgroundColor(ui::Color{0, 0, 0, 0});
    m_popup->setContentView(std::move(panel));
    m_popup->onCloseRequested = [this] { later([this] { dismiss(); }); };
    m_popup->addShortcut(ui::NoModifier, ui::key::Escape, [this] { later([this] { dismiss(); }); });
    m_popup->addShortcut(ui::ControlModifier, 'w', [this] { later([this] { dismiss(); }); });
    m_popup->resize(size);
    ui::Path body;
    const double radius = ui::Theme::current().mediumRadius * 1.5;
    body.addRoundedRect({0, 0, size.width, size.height}, radius, radius);
    m_popup->setBodyShape(body);
    m_popup->show();
    view->shown();
}

void ServerPalette::close()
{
    if (!m_popup)
        return;
    m_popup->hide();
    // La ventana puede ser la que atiende el evento en curso: se destruye después.
    cutefish::base::EventLoop::current()->post([old = std::exchange(m_popup, nullptr)] {});
}

void ServerPalette::dismiss()
{
    // La espera no se abandona: ni con Escape ni con un clic.
    if (!m_stop)
        close();
}

void ServerPalette::browse()
{
    if (m_stop)
        return;
    auto list = std::make_unique<List>();
    List *view = list.get();
    view->onPick = [this](remote::Profile profile) { later([this, profile] { pick(profile); }); };
    view->onManage = [this] {
        later([this] {
            close();
            onManage();
        });
    };
    open(std::move(list));
    view->onResize = [this, view] {
        const ui::SizeF size = view->panelSize();
        m_popup->resize(size);
        ui::Path body;
        const double radius = ui::Theme::current().mediumRadius * 1.5;
        body.addRoundedRect({0, 0, size.width, size.height}, radius, radius);
        m_popup->setBodyShape(body);
    };
}

void ServerPalette::disconnect()
{
    if (!m_tree)
        return;
    m_tree.reset();
    RemoteStore::shared().connections.release(m_window);
    if (onChanged)
        onChanged();
}

void ServerPalette::pick(const remote::Profile &profile)
{
    RemoteStore &store = RemoteStore::shared();
    if (const auto owner = store.connections.windowOf(profile.id)) {
        close();
        if (*owner != m_window && store.showWindow)
            store.showWindow(*owner);
        return;
    }
    // Cambiar de servidor pasa primero por la desconexión, con sus preguntas.
    if (m_tree && onSwitch) {
        close();
        onSwitch([this, profile] { later([this, profile] { pick(profile); }); });
        return;
    }
    const std::optional<std::string> password = store.passwords.get(profile);
    if (!password)
        askPassword(profile);
    else
        connect(profile, *password, std::nullopt);
}

void ServerPalette::askPassword(const remote::Profile &profile, const std::string &error)
{
    auto panel = std::make_unique<Password>(profile.name, profile.rememberPassword, error);
    panel->onCancel = [this] { later([this] { dismiss(); }); };
    panel->onAccept = [this, profile](std::string password, bool remember) {
        later([this, profile, password, remember] { connect(profile, password, remember); });
    };
    open(std::move(panel));
}

/// Con «remember», la contraseña se acaba de escribir y se guarda si sirve.
void ServerPalette::askName(const std::string &title, const std::string &value, std::size_t selected,
                            const std::string &accept, const std::string &error,
                            std::function<void(const std::string &)> done)
{
    if (m_stop)
        return;
    auto panel = std::make_unique<Name>(title, value, selected, accept, error);
    panel->onCancel = [this] { later([this] { dismiss(); }); };
    panel->onAccept = [this, done](std::string name) {
        later([this, done, name] {
            close();
            done(name);
        });
    };
    open(std::move(panel));
}

void ServerPalette::connect(const remote::Profile &profile, const std::string &password, std::optional<bool> remember)
{
    disconnect();
    // Se reserva antes de conectar; si otra ventana se adelantó, se va a ella.
    RemoteStore &store = RemoteStore::shared();
    if (!store.connections.reserve(profile.id, m_window))
        return pick(profile);
    open(std::make_unique<Connecting>(profile.name), true);
    m_stop = std::make_shared<remote::CancelFlag>(false);
    m_job = cutefish::base::runInThread(
        [profile, password, stop = m_stop] { return remote::testConnection(profile, password, *stop); },
        [this, profile, password, remember, stop = m_stop, alive = m_alive](remote::TestResult result) {
            // Un intento cancelado o sustituido ya no cuenta.
            if (*alive && stop == m_stop)
                finish(result, profile, password, remember);
        });
}

void ServerPalette::finish(const remote::TestResult &result, remote::Profile profile, const std::string &password,
                           std::optional<bool> remember)
{
    using remote::Error;
    RemoteStore &store = RemoteStore::shared();
    m_stop.reset();
    close();
    const Error error = result.status.error;
    if (error == Error::None) {
        if (remember) {
            profile.rememberPassword = *remember;
            store.profiles.save(profile);
            store.passwords.set(profile, password);
        }
        m_name = profile.name;
        m_profile = profile.id;
        m_tree = std::make_shared<remote::Tree>(std::make_shared<remote::Browser>(result.session), result.folder,
                                                result.entries);
        if (onChanged)
            onChanged();
        return;
    }
    store.connections.release(m_window);
    if (error == Error::Cancelled)
        return;
    if (error == Error::Login) {
        profile.rememberPassword = remember.value_or(profile.rememberPassword);
        askPassword(profile, tr("Wrong user name or password"));
        return;
    }
    if (error == Error::UnknownHost) {
        m_question = std::make_unique<ui::ConfirmDialog>(
            &m_parent, i18n::format(tr("First connection to “{server}”"), {{"server", profile.host}}),
            i18n::format(tr("The server identifies itself with this key fingerprint:\n\n{fingerprint}\n\nAccept it only if it is the one your hosting gives you."),
                         {{"fingerprint", result.fingerprint}}));
        m_question->setConfirmText(tr("Accept"));
        m_question->setCancelText(tr("Cancel"));
        profile.fingerprint = result.fingerprint;
        m_question->onAccepted = [this, profile, password, remember] {
            later([this, profile, password, remember] {
                RemoteStore::shared().profiles.save(profile);
                connect(profile, password, remember);
            });
        };
        m_question->show();
        return;
    }
    if (error == Error::ChangedHost) {
        m_question = askChangedKey(&m_parent, profile, result.fingerprint);
        profile.fingerprint = result.fingerprint;
        m_question->onAccepted = [this, profile, password, remember] {
            later([this, profile, password, remember] {
                RemoteStore::shared().profiles.save(profile);
                connect(profile, password, remember);
            });
        };
        showKeepingByDefault(*m_question);
        return;
    }
    const std::string message = error == Error::NotFound && result.connected
        ? std::string(tr("The remote path does not exist"))
        : remoteCause(error, result.status.detail, result.connected);
    if (onReport)
        onReport(profile.name, message);
}
