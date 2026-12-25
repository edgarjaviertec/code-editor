#include "ServersDialog.h"

#include "ContentFilters.h"
#include "FieldError.h"
#include "RemoteStore.h"
#include "SearchArea.h"

#include "base/event_loop.h"
#include "base/i18n.h"
#include "base/thread_pool.h"
#include "ui/check_box.h"
#include "ui/color_provider.h"
#include "ui/dialog_window.h"
#include "ui/event.h"
#include "ui/icon.h"
#include "ui/keys.h"
#include "ui/label.h"
#include "ui/list_view.h"
#include "ui/menu.h"
#include "ui/painter.h"
#include "ui/path.h"
#include "ui/theme.h"
#include "ui/window.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

namespace ui = cutefish::ui;
namespace remote = editor::remote;
namespace i18n = cutefish::i18n;
using i18n::tr;

void registerServerGlyphs()
{
    static bool done = false;
    if (std::exchange(done, true))
        return;
    const auto glyph = [](const char *name, const char *body) {
        ui::Icon::registerGlyph(name, std::string(R"(<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16" )"
            R"(viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-linecap="round" stroke-linejoin="round">)")
            + body + "</svg>");
    };
    glyph("editor-plus", R"(<path stroke-width="1.5" d="M8 2.5v11M2.5 8h11"/>)");
    glyph("editor-minus", R"(<path stroke-width="1.5" d="M2.5 8h11"/>)");
    glyph("editor-server", R"(<path stroke-width="1.3" d="M2 3.5h12v4H2zM2 8.5h12v4H2zM4.5 5.5h.01M4.5 10.5h.01"/>)");
}

namespace {

constexpr double kRow = 28;
constexpr double kGap = 8;
/// El formulario respira más a los lados, abajo y entre grupos.
constexpr double kFormMargin = 16;
constexpr double kFormWidth = 416;
constexpr double kListWidth = 520;

RemoteStore &servers()
{
    return RemoteStore::shared();
}

std::string trimmed(const std::string &text)
{
    const auto first = text.find_first_not_of(' ');
    return first == std::string::npos ? std::string() : text.substr(first, text.find_last_not_of(' ') - first + 1);
}

std::string lower(std::string text)
{
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

void glyphs()
{
    registerEditorGlyphs();
    registerServerGlyphs();
}

/// Se elige, no se escribe: el marco del campo y la línea con galón de la máscara.
class SelectField final : public ui::View {
public:
    explicit SelectField(std::vector<std::string> items)
        : m_items(std::move(items))
    {
        m_label = addChild<ui::Label>();
        m_chevron = addChild<ui::Icon>("editor-chevron", 12);
    }

    int index() const { return m_index; }
    void setIndex(int index)
    {
        m_index = index;
        m_label->setText(m_items.at(static_cast<std::size_t>(index)));
        requestLayout();
    }
    void setWarning(bool warning)
    {
        m_warning = warning;
        requestPaint();
    }
    std::function<void()> onChanged;

    bool acceptsPointer() const override { return true; }
    bool acceptsFocus() const override { return true; }

protected:
    void layout() override
    {
        const ui::SizeF text = m_label->sizeHint();
        m_label->setGeometry({10, std::round((geometry().height - text.height) / 2), std::ceil(text.width) + 2,
                              text.height});
        m_chevron->setColor(ui::Theme::current().disabledText);
        m_chevron->setGeometry({geometry().width - 18, std::round((geometry().height - 12) / 2), 12, 12});
    }
    void paint(ui::Painter &painter) override
    {
        drawFieldBox(painter, localRect(), m_focused);
        if (m_warning && !m_focused)
            painter.drawRoundedRect(localRect(), {ui::Theme::current().mediumRadius, 0, ui::Corners::Circular},
                                    ui::Color{0, 0, 0, 0}, 1, ui::Color{0xd6, 0x9e, 0x00, 0xff});
        painter.fillRect({geometry().width - 24, 1, 1, geometry().height - 2},
                         ui::Theme::current().text.withAlpha(0.16));
    }
    void focusIn(ui::FocusReason) override
    {
        m_focused = true;
        requestPaint();
    }
    void focusOut() override
    {
        m_focused = false;
        requestPaint();
    }
    void pointerPress(const ui::PointerEvent &) override { setFocus(); }
    void pointerRelease(const ui::PointerEvent &event) override
    {
        if (localRect().contains(event.position))
            open();
    }
    bool keyPress(const ui::KeyEvent &event) override
    {
        if (event.key != ui::key::Space && event.key != ui::key::Down)
            return false;
        open();
        return true;
    }

private:
    void open()
    {
        m_menu = std::make_unique<ui::Menu>();
        m_menu->setDropDown(true);
        m_menu->setMinimumWidth(geometry().width);
        for (int i = 0; i < static_cast<int>(m_items.size()); ++i) {
            const std::size_t item = m_menu->addItem(m_items[static_cast<std::size_t>(i)], [this, i] {
                if (i == m_index)
                    return;
                setIndex(i);
                if (onChanged)
                    onChanged();
            });
            m_menu->setItemChecked(item, i == m_index);
        }
        m_menu->popup(window(), mapToWindow({0, geometry().height + 4}));
    }

    std::vector<std::string> m_items;
    int m_index = 0;
    ui::Label *m_label;
    ui::Icon *m_chevron;
    std::unique_ptr<ui::Menu> m_menu;
    bool m_focused = false;
    bool m_warning = false;
};

/// Un perfil conectado: hay que desconectarlo en su ventana, y se ofrece ir a ella.
std::unique_ptr<ui::ConfirmDialog> refuseInUse(ui::Window *over, const std::string &name,
                                               remote::Connections::Window owner)
{
    auto question = std::make_unique<ui::ConfirmDialog>(
        over, i18n::format(tr("“{name}” is connected"), {{"name", name}}), tr("Disconnect it first."));
    question->setConfirmText(tr("Show Window"));
    question->setCancelText(tr("Cancel"));
    question->onAccepted = [owner] {
        if (servers().showWindow)
            servers().showWindow(owner);
    };
    question->show();
    return question;
}

/// La marca junto a «Probar conexión»: palomita en verde o tacha en rojo.
class TestMark final : public ui::View {
public:
    void show(bool valid)
    {
        m_valid = valid;
        setVisible(true);
        requestPaint();
    }

protected:
    void paint(ui::Painter &painter) override
    {
        painter.drawRoundedRect(localRect(), {localRect().width / 2, 0, ui::Corners::Circular},
                                m_valid ? ui::Color{0x34, 0xc7, 0x59, 0xff} : ui::Color{0xff, 0x45, 0x3a, 0xff});
        const ui::Color white{255, 255, 255, 255};
        if (m_valid) {
            painter.drawLine({4.6, 8.2}, {7, 10.6}, white, 1.8);
            painter.drawLine({7, 10.6}, {11.6, 5.4}, white, 1.8);
        } else {
            painter.drawLine({5.4, 5.4}, {10.6, 10.6}, white, 1.8);
            painter.drawLine({5.4, 10.6}, {10.6, 5.4}, white, 1.8);
        }
    }

private:
    bool m_valid = true;
};

/// El formulario de un servidor. Los errores salen en el globo del campo que los causa.
class Form final : public ui::View {
public:
    Form(remote::Profile profile, std::function<void(std::string)> done)
        : m_profile(std::move(profile))
        , m_done(std::move(done))
        , m_trustedHost(m_profile.host)
        , m_trustedPort(m_profile.port)
        , m_fingerprint(m_profile.fingerprint)
    {
        build();
    }
    ~Form() override { cancelTest(); }

    void focusName() { m_name->focus(); }
    /// El globo necesita la ventana colocada: se llama después de mostrarla.
    void warnIfPlain()
    {
        const bool plain = m_kind->index() == static_cast<int>(remote::Protocol::Ftp);
        m_kind->setWarning(plain);
        if (plain)
            m_warning.show(*m_kind, tr("The password and files are sent unencrypted"), false, true);
        else
            m_warning.hide();
    }

    ui::SizeF sizeHint() const override { return {kFormWidth, buttonsTop() + buttonHeight() + kFormMargin}; }

protected:
    void layout() override
    {
        const double right = kFormWidth - kFormMargin;
        double column = 0;
        for (ui::Label *label : m_labels)
            column = std::max(column, std::ceil(label->sizeHint().width));
        const double start = kFormMargin + column + kGap;
        const auto label = [&](ui::Label *view, double x, double width, double y) {
            const double height = view->sizeHint().height;
            view->setGeometry({x, std::round(y + (kRow - height) / 2), width, height});
        };
        const double rows[] = {0, 36, 72, 108, 144, 202};
        for (std::size_t i = 0; i < m_labels.size(); ++i)
            label(m_labels[i], kFormMargin, column, rows[i]);
        m_name->setGeometry({start, rows[0], right - start, kRow});
        m_kind->setGeometry({start, rows[1], right - start, kRow});
        const double portX = right - 56, portWidth = std::ceil(m_portLabel->sizeHint().width);
        const double labelX = portX - kGap - portWidth;
        m_host->setGeometry({start, rows[2], labelX - kGap - start, kRow});
        label(m_portLabel, labelX, portWidth, rows[2]);
        m_port->setGeometry({portX, rows[2], 56, kRow});
        m_user->setGeometry({start, rows[3], right - start, kRow});
        m_password->setGeometry({start, rows[4], right - start, kRow});
        m_remember->setGeometry({start, 180, right - start, 14});
        m_path->setGeometry({start, rows[5], right - start, kRow});
        m_passive->setGeometry({start, 238, right - start, 14});

        const double top = buttonsTop(), height = buttonHeight();
        const auto width = [](ui::DialogButton *button, double minimum) {
            return std::max(minimum, std::ceil(button->sizeHint().width));
        };
        const double testWidth = width(m_test, 122), saveWidth = width(m_save, 66), cancelWidth = width(m_cancel, 72);
        m_test->setGeometry({kFormMargin, top, testWidth, height});
        m_save->setGeometry({right - saveWidth, top, saveWidth, height});
        m_cancel->setGeometry({right - saveWidth - kGap - cancelWidth, top, cancelWidth, height});
        const ui::RectF mark{kFormMargin + testWidth + kGap, std::round(top + (height - 16) / 2), 16, 16};
        m_spinner->setGeometry(mark);
        m_mark->setGeometry(mark);
    }

private:
    double buttonHeight() const { return std::ceil(m_save->sizeHint().height); }
    /// El modo pasivo solo existe en FTP y FTPS.
    double buttonsTop() const { return m_kind->index() == 0 ? 230 + kFormMargin : 252 + kFormMargin; }

    FilterField *field(const std::string &text, const char *name)
    {
        FilterField *created = addChild<FilterField>();
        created->setEditorName(name);
        created->setText(text);
        created->onTextChanged = [this] { changed(); };
        created->onKey = [this](const ui::KeyEvent &event) {
            if (event.key != ui::key::Return)
                return false;
            save();
            return true;
        };
        return created;
    }

    void build()
    {
        glyphs();
        for (const char *text : {"Name:", "Protocol:", "Server:", "User:", "Password:", "Folder:"}) {
            m_labels.push_back(addChild<ui::Label>(tr(text)));
            m_labels.back()->setTextAlignment(ui::Label::TextAlignment::Right);
        }
        m_portLabel = addChild<ui::Label>(tr("Port:"));
        m_name = field(m_profile.name, "editor:serverName");
        // El orden es el de remote::Protocol.
        m_kind = addChild<SelectField>(std::vector<std::string>{"SFTP", tr("FTPS (encrypted)"),
                                                                tr("FTP (unencrypted)")});
        m_kind->setName("editor:serverProtocol");
        m_kind->setIndex(static_cast<int>(m_profile.protocol));
        m_portKind = m_profile.protocol;
        m_host = field(m_profile.host, "editor:serverHost");
        m_port = field(std::to_string(m_profile.port ? m_profile.port : remote::defaultPort(m_profile.protocol)),
                       "editor:serverPort");
        m_user = field(m_profile.user, "editor:serverUser");
        std::optional<std::string> saved;
        if (!m_profile.id.empty())
            saved = servers().passwords.get(m_profile);
        m_unreadPassword = !m_profile.id.empty() && m_profile.rememberPassword && !saved;
        m_password = field(saved.value_or(""), "editor:serverPassword");
        m_password->setPassword();
        m_remember = addChild<ui::CheckBox>(tr("Remember password"));
        m_remember->setChecked(m_profile.rememberPassword);
        m_remember->onToggled = [this](bool) { changed(); };
        m_path = field(m_profile.path, "editor:serverPath");
        m_passive = addChild<ui::CheckBox>(tr("Passive mode"));
        m_passive->setChecked(m_profile.passive);
        m_passive->setVisible(m_profile.protocol != remote::Protocol::Sftp);
        m_passive->onToggled = [this](bool) { changed(); };
        m_kind->onChanged = [this] { kindChanged(); };

        m_test = addChild<ui::DialogButton>(tr("Test Connection"), false);
        m_test->setName("editor:serverTest");
        m_test->onClicked = [this] { test(); };
        m_spinner = addChild<Spinner>();
        m_mark = addChild<TestMark>();
        m_mark->setVisible(false);
        m_cancel = addChild<ui::DialogButton>(tr("Cancel"), false);
        m_cancel->onClicked = [this] { m_done({}); };
        m_save = addChild<ui::DialogButton>(tr("Save"), true);
        m_save->setName("editor:serverSave");
        m_save->onClicked = [this] { save(); };
    }

    /// Lo escrito. Un puerto que no es un número queda fuera de rango.
    remote::Profile draft() const
    {
        remote::Profile draft = m_profile;
        draft.name = trimmed(m_name->text());
        draft.protocol = static_cast<remote::Protocol>(m_kind->index());
        draft.host = trimmed(m_host->text());
        const std::string port = trimmed(m_port->text());
        int number = 0;
        if (!port.empty()) {
            const auto [end, error] = std::from_chars(port.data(), port.data() + port.size(), number);
            if (error != std::errc() || end != port.data() + port.size() || number <= 0)
                number = -1;
        }
        draft.port = number == remote::defaultPort(draft.protocol) ? 0 : number;
        draft.user = trimmed(m_user->text());
        draft.path = m_path->text();
        draft.passive = m_passive->isChecked();
        draft.rememberPassword = m_remember->isChecked();
        draft.fingerprint = draft.host == m_trustedHost && draft.port == m_trustedPort ? m_fingerprint : "";
        return draft;
    }

    void cancelTest()
    {
        if (m_stop)
            m_stop->store(true);
        m_stop.reset();
        m_job = {};
    }

    /// La marca y el error eran de los datos anteriores.
    void changed()
    {
        if (!m_save)
            return;
        cancelTest();
        m_spinner->setActive(false);
        m_test->setEnabled(true);
        m_mark->setVisible(false);
        clearError();
    }

    void kindChanged()
    {
        const auto next = static_cast<remote::Protocol>(m_kind->index());
        if (m_port->text() == std::to_string(remote::defaultPort(m_portKind)))
            m_port->setText(std::to_string(remote::defaultPort(next)));
        m_portKind = next;
        m_passive->setVisible(next != remote::Protocol::Sftp);
        changed();
        if (window())
            window()->setFitsContentHeight(true);
        requestLayout();
        warnIfPlain();
    }

    void clearError()
    {
        if (m_errorField)
            std::exchange(m_errorField, nullptr)->setError({});
        m_other.hide();
    }

    void show(FilterField *at, const std::string &message)
    {
        clearError();
        m_errorField = at;
        at->setError(message);
    }

    /// True si el perfil se puede usar; si no, señala el campo.
    bool check(const remote::Profile &draft)
    {
        switch (remote::problemWith(draft)) {
        case remote::ProfileProblem::None: return true;
        case remote::ProfileProblem::Name: show(m_name, tr("Enter a name")); break;
        case remote::ProfileProblem::Host: show(m_host, tr("Enter only the server name, without ftp:// or folders")); break;
        case remote::ProfileProblem::User: show(m_user, tr("Enter the user name")); break;
        case remote::ProfileProblem::Port: show(m_port, tr("The port is a number from 1 to 65535")); break;
        case remote::ProfileProblem::Text: show(m_path, tr("Line breaks are not allowed")); break;
        }
        return false;
    }

    void test()
    {
        remote::Profile draft = this->draft();
        // Para probar no hace falta haberle puesto nombre.
        if (draft.name.empty())
            draft.name = draft.host;
        clearError();
        m_mark->setVisible(false);
        if (!check(draft))
            return;
        cancelTest();
        m_test->setEnabled(false);
        m_spinner->setActive(true);
        m_stop = std::make_shared<remote::CancelFlag>(false);
        m_job = cutefish::base::runInThread(
            [draft, password = m_password->text(), stop = m_stop] {
                return remote::testConnection(draft, password, *stop);
            },
            [this, draft, stop = m_stop](remote::TestResult result) {
                // Una prueba cancelada o sustituida ya no cuenta.
                if (stop != m_stop)
                    return;
                m_spinner->setActive(false);
                m_test->setEnabled(true);
                finish(result, draft);
            });
    }

    void finish(const remote::TestResult &result, const remote::Profile &draft)
    {
        using remote::Error;
        const Error error = result.status.error;
        if (error == Error::UnknownHost) {
            confirm(result.fingerprint, draft);
            return;
        }
        m_mark->show(error == Error::None);
        if (error == Error::None)
            return;
        if (error == Error::Login)
            show(m_password, tr("Wrong user name or password"));
        else if (error == Error::ChangedHost)
            show(m_host, tr("The server key is not the accepted one"));
        else if (error == Error::Certificate)
            show(m_host, tr("The server certificate is not valid"));
        else if (error == Error::Network)
            show(m_host, tr("The server was not found or does not respond"));
        else if (error == Error::Encryption)
            m_other.show(*m_kind, tr("The server does not accept encryption"));
        else if (error == Error::NotFound && result.connected)
            show(m_path, tr("The folder does not exist"));
        else if (error == Error::Denied && result.connected)
            show(m_path, tr("No permission to open the folder"));
        else
            m_other.show(*m_test, i18n::format(tr("Could not connect: {detail}"), {{"detail", result.status.detail}}));
    }

    void confirm(const std::string &offered, const remote::Profile &draft)
    {
        m_question = std::make_unique<ui::ConfirmDialog>(
            window(), i18n::format(tr("First connection to “{server}”"), {{"server", draft.host}}),
            i18n::format(tr("The server identifies itself with this key fingerprint:\n\n{fingerprint}\n\nAccept it only if it is the one your hosting gives you."),
                         {{"fingerprint", offered}}));
        m_question->setConfirmText(tr("Accept"));
        m_question->setCancelText(tr("Cancel"));
        m_question->onAccepted = [this, offered, draft] {
            const remote::Profile now = this->draft();
            if (now.host != draft.host || now.port != draft.port)
                return;
            // La huella aceptada se guarda con el perfil al pulsar Guardar.
            m_trustedHost = draft.host;
            m_trustedPort = draft.port;
            m_fingerprint = offered;
            test();
        };
        m_question->show();
    }

    void save()
    {
        const remote::Profile draft = this->draft();
        clearError();
        if (!check(draft))
            return;
        const bool moved = draft.protocol != m_profile.protocol || draft.host != m_profile.host
            || draft.port != m_profile.port || draft.user != m_profile.user || draft.path != m_profile.path;
        if (const auto owner = servers().connections.windowOf(m_profile.id); owner && moved) {
            m_question = refuseInUse(window(), m_profile.name, *owner);
            return;
        }
        const std::string id = servers().profiles.save(draft);
        if (id.empty()) {
            show(m_name, tr("The server could not be saved."));
            return;
        }
        m_profile.id = id;
        const std::string password = m_password->text();
        // Había que recordarla y no se pudo leer: el campo vacío no la borra.
        const bool keep = password.empty() && m_unreadPassword && draft.rememberPassword;
        remote::Profile stored = draft;
        stored.id = id;
        bool saved = true;
        if (!password.empty())
            saved = servers().passwords.set(stored, password);
        else if (!keep)
            saved = servers().passwords.forget(id);
        if (!saved) {
            show(m_password, tr("The server was saved, but not the password"));
            return;
        }
        m_done(id);
    }

    remote::Profile m_profile;
    std::function<void(std::string)> m_done;
    /// La huella aceptada vale para este servidor y puerto; al cambiarlos se descarta.
    std::string m_trustedHost;
    int m_trustedPort;
    std::string m_fingerprint;
    remote::Protocol m_portKind = remote::Protocol::Sftp;
    bool m_unreadPassword = false;

    std::vector<ui::Label *> m_labels;
    ui::Label *m_portLabel = nullptr;
    FilterField *m_name = nullptr, *m_host = nullptr, *m_port = nullptr, *m_user = nullptr, *m_password = nullptr,
                *m_path = nullptr;
    SelectField *m_kind = nullptr;
    ui::CheckBox *m_remember = nullptr, *m_passive = nullptr;
    ui::DialogButton *m_test = nullptr, *m_cancel = nullptr, *m_save = nullptr;
    Spinner *m_spinner = nullptr;
    TestMark *m_mark = nullptr;
    FilterField *m_errorField = nullptr;
    FieldError m_warning, m_other;
    std::shared_ptr<remote::CancelFlag> m_stop;
    cutefish::base::Job m_job;
    std::unique_ptr<ui::ConfirmDialog> m_question;
};

/// Una fila: nombre a la izquierda y servidor a la derecha.
class Row final : public ui::View {
public:
    Row()
    {
        m_icon = addChild<ui::Icon>("editor-server", 14);
        m_name = addChild<ui::Label>();
        m_name->setElide(ui::Label::Elide::Right);
        m_host = addChild<ui::Label>();
        m_host->setElide(ui::Label::Elide::Middle);
        m_host->setTextAlignment(ui::Label::TextAlignment::Right);
    }

    void bind(const remote::Profile &profile, bool selected)
    {
        id = profile.id;
        m_selected = selected;
        m_name->setText(profile.name);
        m_host->setText(profile.host);
        const ui::Theme &theme = ui::Theme::current();
        const ui::Color white{255, 255, 255, 255};
        m_name->setColor(selected ? white : theme.text);
        m_host->setColor(selected ? white : theme.disabledText);
        m_icon->setColor(selected ? white : theme.disabledText);
        requestLayout();
        requestPaint();
    }

    std::string id;
    std::function<void(const std::string &, const ui::PointerEvent &, Row &)> onPress;

    bool acceptsPointer() const override { return true; }

protected:
    void layout() override
    {
        const double width = geometry().width, height = geometry().height;
        const double text = m_name->sizeHint().height;
        const double y = std::round((height - text) / 2);
        const double host = std::min(std::ceil(m_host->sizeHint().width) + 2, width * 0.55);
        m_icon->setGeometry({8, std::round((height - 14) / 2), 14, 14});
        m_host->setGeometry({width - 8 - host, y, host, text});
        m_name->setGeometry({30, y, std::max(0.0, width - 30 - host - 16), text});
    }
    void paint(ui::Painter &painter) override
    {
        if (m_selected)
            painter.drawRoundedRect(localRect(), {ui::Theme::current().mediumRadius, 0, ui::Corners::Circular},
                                    ui::Theme::current().highlight);
    }
    void pointerPress(const ui::PointerEvent &event) override
    {
        if (onPress)
            onPress(id, event, *this);
    }

private:
    ui::Icon *m_icon;
    ui::Label *m_name, *m_host;
    bool m_selected = false;
};

/// La lista de servidores con su buscador y sus botones.
class Browser final : public ui::View {
public:
    static constexpr double kHeight = 294;

    Browser(std::function<void(remote::Profile)> edit, std::function<void(std::string)> remove,
            std::function<void()> done)
        : m_edit(std::move(edit))
        , m_remove(std::move(remove))
    {
        glyphs();
        m_search = addChild<FilterField>(tr("Search"));
        m_search->setEditorName("editor:serverSearch");
        m_search->addClear();
        m_search->onTextChanged = [this] { reload(); };
        m_search->onKey = [this](const ui::KeyEvent &event) { return key(event); };
        m_list = addChild<ui::ListView>();
        m_list->setName("editor:serverList");
        m_list->setRowHeight(kRow);
        m_list->setSpacing(4);
        m_list->createItem = [this] {
            auto row = std::make_unique<Row>();
            row->onPress = [this](const std::string &id, const ui::PointerEvent &event, Row &at) {
                press(id, event, at);
            };
            return row;
        };
        m_list->bindItem = [this](ui::View *item, std::size_t row) {
            static_cast<Row *>(item)->bind(m_shown[row], m_shown[row].id == m_selected);
        };
        m_add = addChild<GlyphButton>("editor-plus", 13.0, tr("New Server"));
        m_add->setName("editor:serverAdd");
        m_add->onClicked = [this] {
            remote::Profile fresh;
            // Como en Mac, un servidor nuevo empieza recordando la contraseña.
            fresh.rememberPassword = true;
            m_edit(fresh);
        };
        m_delete = addChild<GlyphButton>("editor-minus", 13.0, tr("Delete Server"));
        m_delete->setName("editor:serverDelete");
        m_delete->onClicked = [this] {
            if (selected())
                m_remove(m_selected);
        };
        m_close = addChild<ui::DialogButton>(tr("Close"), true);
        m_close->onClicked = std::move(done);
        reload();
    }

    ui::SizeF sizeHint() const override { return {kListWidth, kHeight}; }

    void focusSearch() { m_search->focus(); }

    void reload(const std::string &select = {})
    {
        if (!select.empty()) {
            m_selected = select;
            m_search->setText("");
        }
        const std::string text = lower(m_search->text());
        m_shown.clear();
        for (const remote::Profile &profile : servers().profiles.profiles()) {
            if (text.empty() || lower(profile.name).find(text) != std::string::npos
                || lower(profile.host).find(text) != std::string::npos)
                m_shown.push_back(profile);
        }
        std::sort(m_shown.begin(), m_shown.end(), [](const remote::Profile &a, const remote::Profile &b) {
            return lower(a.name) < lower(b.name);
        });
        m_list->setRowCount(m_shown.size());
        m_list->reload();
    }

protected:
    void layout() override
    {
        const double width = geometry().width - 2 * kGap;
        m_search->setGeometry({kGap, 0, width, kRow});
        m_box = {kGap, kRow + kGap, width, 210};
        m_list->setGeometry({m_box.x + kGap, m_box.y + kGap, m_box.width - 2 * kGap, m_box.height - 32 - 2 * kGap});
        m_add->setGeometry({m_box.x + 4, m_box.y + m_box.height - 29, 26, 26});
        m_delete->setGeometry({m_box.x + 32, m_box.y + m_box.height - 29, 26, 26});
        const double buttonWidth = std::max(72.0, std::ceil(m_close->sizeHint().width));
        const double buttonHeight = std::ceil(m_close->sizeHint().height);
        m_close->setGeometry({geometry().width - kGap - buttonWidth, m_box.y + m_box.height + kGap, buttonWidth,
                              buttonHeight});
    }
    void paint(ui::Painter &painter) override
    {
        drawFieldBox(painter, m_box, false);
        painter.fillRect({m_box.x + 1, m_box.y + m_box.height - 32, m_box.width - 2, 1},
                         ui::Theme::current().text.withAlpha(0.12));
    }

private:
    const remote::Profile *selected() const
    {
        for (const remote::Profile &profile : m_shown) {
            if (profile.id == m_selected)
                return &profile;
        }
        return nullptr;
    }

    void press(const std::string &id, const ui::PointerEvent &event, Row &row)
    {
        const bool again = id == m_selected;
        m_selected = id;
        const remote::Profile *profile = selected();
        if (!profile)
            return;
        const remote::Profile copy = *profile;
        if (event.button == ui::MouseButton::Right) {
            menu(copy, row.mapToWindow(event.position));
        } else if (again && event.clickCount == 2) {
            m_edit(copy);
            return;
        }
        m_list->reload();
    }

    void menu(const remote::Profile &profile, ui::PointF at)
    {
        m_menu = std::make_unique<ui::Menu>();
        m_menu->addItem(tr("Edit…"), [this, profile] { m_edit(profile); });
        m_menu->addItem(tr("Duplicate"), [this, profile] {
            // Todo menos la contraseña, que de una cuenta a otra suele cambiar.
            remote::Profile copy = profile;
            copy.id.clear();
            copy.name = i18n::format(tr("{name} copy"), {{"name", profile.name}});
            const std::string id = servers().profiles.save(copy);
            if (!id.empty())
                reload(id);
        });
        m_menu->addItem(tr("Delete…"), [this, id = profile.id] { m_remove(id); });
        m_menu->popup(window(), at);
    }

    /// Flechas e Intro desde el buscador.
    bool key(const ui::KeyEvent &event)
    {
        if (event.key != ui::key::Up && event.key != ui::key::Down && event.key != ui::key::Return)
            return false;
        if (m_shown.empty())
            return true;
        const remote::Profile *current = selected();
        if (event.key == ui::key::Return) {
            if (current)
                m_edit(*current);
            return true;
        }
        std::ptrdiff_t index = -1;
        for (std::size_t i = 0; i < m_shown.size(); ++i) {
            if (m_shown[i].id == m_selected)
                index = static_cast<std::ptrdiff_t>(i);
        }
        index += event.key == ui::key::Down ? 1 : -1;
        index = std::clamp<std::ptrdiff_t>(index, 0, static_cast<std::ptrdiff_t>(m_shown.size()) - 1);
        m_selected = m_shown[static_cast<std::size_t>(index)].id;
        m_list->reload();
        m_list->scrollToRow(static_cast<std::size_t>(index));
        return true;
    }

    std::function<void(remote::Profile)> m_edit;
    std::function<void(std::string)> m_remove;
    FilterField *m_search;
    ui::ListView *m_list;
    GlyphButton *m_add, *m_delete;
    ui::DialogButton *m_close;
    ui::RectF m_box;
    std::vector<remote::Profile> m_shown;
    std::string m_selected;
    std::unique_ptr<ui::Menu> m_menu;
};

}

/// Los diálogos abiertos. Cada cierre se pospone: quien lo pide está atendiendo un evento suyo.
class ServersDialog::List {
public:
    List(ui::Window &parent, std::function<void()> closed)
        : m_closed(std::move(closed))
        , m_dialog(&parent, tr("Servers"), kListWidth)
    {
        auto browser = std::make_unique<Browser>(
            [this](remote::Profile profile) { later([this, profile] { edit(profile); }); },
            [this](std::string id) { later([this, id] { remove(id); }); }, [this] { m_dialog.close(); finish(); });
        m_browser = browser.get();
        // Como en Mac, se cierra con «Cerrar» o Escape: sin la «×» del toolkit.
        m_dialog.setCloseVisible(false);
        m_dialog.setEdgeToEdge(true);
        m_dialog.setContentView(std::move(browser));
        m_dialog.onClosed = [this] { finish(); };
        m_dialog.window()->addShortcut(ui::NoModifier, ui::key::Escape, [this] { m_dialog.close(); finish(); });
        m_dialog.show();
        m_browser->focusSearch();
        if (!servers().readable) {
            m_question = std::make_unique<ui::ConfirmDialog>(m_dialog.window(), tr("The saved servers could not be read."),
                                                             tr("The file will not be changed."));
            m_question->setCancelVisible(false);
            m_question->show();
        }
    }
    ~List() { *m_alive = false; }

    void activate() { m_dialog.window()->activate(); }

private:
    void later(std::function<void()> task)
    {
        cutefish::base::EventLoop::current()->post([alive = m_alive, task = std::move(task)] {
            if (*alive)
                task();
        });
    }

    void finish()
    {
        if (!std::exchange(m_finished, true))
            cutefish::base::EventLoop::current()->post(m_closed);
    }

    void edit(const remote::Profile &profile)
    {
        if (m_formDialog) {
            m_formDialog->window()->activate();
            return;
        }
        m_formDialog = std::make_unique<ui::DialogWindow>(m_dialog.window(),
                                                          profile.id.empty() ? tr("New Server") : tr("Edit Server"),
                                                          kFormWidth);
        auto form = std::make_unique<Form>(profile, [this](std::string id) { later([this, id] { closeForm(id); }); });
        Form *view = form.get();
        m_formDialog->setCloseVisible(false);
        m_formDialog->setEdgeToEdge(true);
        m_formDialog->setContentView(std::move(form));
        m_formDialog->onClosed = [this] { later([this] { closeForm({}); }); };
        m_formDialog->window()->addShortcut(ui::NoModifier, ui::key::Escape,
                                            [this] { later([this] { closeForm({}); }); });
        m_formDialog->window()->setFitsContentHeight(true);
        m_formDialog->show();
        view->focusName();
        view->warnIfPlain();
    }

    void closeForm(const std::string &id)
    {
        if (!m_formDialog)
            return;
        m_formDialog->window()->activate();
        m_formDialog.reset();
        m_browser->reload(id);
        m_dialog.window()->activate();
    }

    void remove(const std::string &id)
    {
        const remote::Profile *profile = servers().profiles.find(id);
        if (!profile)
            return;
        if (const auto owner = servers().connections.windowOf(id)) {
            m_question = refuseInUse(m_dialog.window(), profile->name, *owner);
            return;
        }
        m_question = std::make_unique<ui::ConfirmDialog>(
            m_dialog.window(), i18n::format(tr("Delete “{name}”?"), {{"name", profile->name}}),
            tr("Its saved password is deleted too."));
        m_question->setConfirmText(tr("Delete"));
        m_question->setCancelText(tr("Cancel"));
        m_question->setDestructive(true);
        m_question->onAccepted = [this, id] {
            if (servers().profiles.remove(id))
                servers().passwords.forget(id);
            m_browser->reload();
        };
        m_question->show();
    }

    std::function<void()> m_closed;
    ui::DialogWindow m_dialog;
    Browser *m_browser = nullptr;
    std::unique_ptr<ui::DialogWindow> m_formDialog;
    std::unique_ptr<ui::ConfirmDialog> m_question;
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
    bool m_finished = false;
};

ServersDialog::ServersDialog() = default;
ServersDialog::~ServersDialog() = default;

void ServersDialog::open(ui::Window &parent)
{
    if (m_list)
        m_list->activate();
    else
        m_list = std::make_unique<List>(parent, [this] { m_list.reset(); });
}

void ServersDialog::close()
{
    m_list.reset();
}
