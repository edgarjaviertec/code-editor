#include "FilePalette.h"

#include "CodeLayout.h"
#include "SearchArea.h"
#include "EditorTheme.h"
#include "base/i18n.h"
#include "ui/button.h"
#include "ui/dialog_window.h"
#include "base/event_loop.h"
#include "base/thread_pool.h"
#include "editor/FileSearch.hpp"
#include "ui/check_box.h"
#include "ui/color_provider.h"
#include "ui/text_field.h"
#include "ui/event.h"
#include "ui/icon.h"
#include "ui/keys.h"
#include "ui/label.h"
#include "ui/list_view.h"
#include "ui/painter.h"
#include "ui/scroll_view.h"
#include "ui/search_field.h"
#include "ui/theme.h"
#include "ui/window.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iterator>
#include <utility>

namespace i18n = cutefish::i18n;
using i18n::tr;

namespace ui = cutefish::ui;

namespace {

// Del borde del panel al campo y a la selección van 8 a la vista, más el grosor del borde (ver edge()).
constexpr double kEdgeGap = 8;
// Del texto de una fila al borde de su selección.
constexpr double kTextPadding = 10;
constexpr double kRow = 28;
// La selección deja 1 de aire arriba y abajo de su fila.
constexpr double kRowInset = 1;
// Del campo a la lista: con el aire de la fila, 8 hasta la primera selección.
constexpr double kListGap = 7;
// Del campo al contador cuando no hay filas.
constexpr double kEmptyGap = 1;
// Del contador: arriba, hasta la última selección (8 con el aire de la fila), y abajo, hasta el borde.
// Calibrados midiendo a escala 1,25 el texto contra la selección y el borde.
constexpr double kStatusAbove = 3.8;
constexpr double kStatusBelow = 5.2;
// Filas visibles: hasta 5, y nunca menos de 3 mientras haya resultados que mostrar.
constexpr std::size_t kVisibleRows = 5;
constexpr std::size_t kMinimumRows = 3;
constexpr std::size_t kLimit = 100;
// Carpetas por tramo: lo bastante pequeño para atender pronto la última consulta.
constexpr std::size_t kDirectoriesPerStep = 32;
constexpr std::chrono::milliseconds kDebounce{40};
// Buscar en el contenido cuesta más que filtrar nombres.
constexpr std::chrono::milliseconds kContentDebounce{150};
// Aire entre las partes de «Buscar en archivos».
constexpr double kGap = 8;
constexpr double kScopeRow = 28;
constexpr double kDirectoryRow = 28;
// La zona que ocupa «Nothing found.».
constexpr double kEmptyZone = 140;
constexpr std::size_t kContentRows = 5;
constexpr int kPreviewLines = 5;
constexpr double kFooter = 32;
// Con los botones de reemplazar: 8 arriba y abajo de ellos.
constexpr double kReplaceButton = 28;
constexpr double kReplaceFooter = kReplaceButton + 16;
// Sin contador debajo: el aire que separa la lista de la vista previa y el final del panel.
constexpr double kTightGap = 4;
constexpr std::chrono::milliseconds kPreviewDelay{80};
// «Ir a línea».
constexpr double kLineMargin = 16;
constexpr double kLineHeight = 116;
constexpr double kLineRow = 28;
constexpr double kLineButton = 80;

}

/// El campo reparte flechas, Enter y Escape a la paleta.
class FilePalette::Field final : public ui::SearchField {
public:
    explicit Field(FilePalette &palette) : ui::SearchField(tr("Go to File")), m_palette(palette)
    {
        m_error.focused = [this] { return hasFocus(); };
    }

    void setHint(const std::string &hint) { setPlaceholder(hint); }

    void setError(const std::string &message)
    {
        m_error.show(*this, message);
        requestPaint();
    }
    FieldError &error() { return m_error; }

    /// Sin lupa ni botón de borrar mientras pide una línea.
    void setPlain(bool plain)
    {
        if (m_plain == plain)
            return;
        m_plain = plain;
        setPlaceholder(plain ? tr("Line:column") : tr("Go to File"));
        for (const auto &child : children())
            child->setVisible(true);
        // Devuelve los márgenes de los iconos y la visibilidad del botón según el texto.
        setIconMetrics(12, 8, 7);
        SearchField::textChanged();
        applyPlain();
        requestLayout();
        requestPaint();
    }

protected:
    // SearchField::paint dibuja su propio marco, así que se salta y se llama al de TextField.
    void paint(ui::Painter &painter) override
    {
        drawFieldBox(painter, localRect(), hasFocus(), !m_error.message().empty());
        ui::TextField::paint(painter);
    }

    void focusIn(ui::FocusReason reason) override
    {
        SearchField::focusIn(reason);
        m_error.restore();
        requestPaint();
    }

    void focusOut() override
    {
        SearchField::focusOut();
        m_error.hide();
        requestPaint();
    }

    void layout() override
    {
        SearchField::layout();
        applyPlain();
    }

    void textChanged() override
    {
        SearchField::textChanged();
        applyPlain();
    }

    bool keyPress(const ui::KeyEvent &event) override
    {
        // Durante una composición esas teclas son del método de entrada.
        if (preedit().empty() && m_palette.handleKey(event))
            return true;
        return SearchField::keyPress(event);
    }

private:
    FieldError m_error;
    // Las lupas son vistas hijas privadas del campo del toolkit: solo se pueden ocultar así.
    void applyPlain()
    {
        if (!m_plain)
            return;
        for (const auto &child : children())
            child->setVisible(false);
        setTextMargins(12, 12);
    }

    FilePalette &m_palette;
    bool m_plain = false;
};

class FilePalette::Row final : public ui::View {
public:
    explicit Row(FilePalette &palette) : m_palette(palette)
    {
        setName("editor:paletteRow");
        m_name = addChild<ui::Label>();
        m_name->setElide(ui::Label::Elide::Middle);
        m_folder = addChild<ui::Label>();
        m_folder->setElide(ui::Label::Elide::Middle);
    }

    void bind(std::size_t index)
    {
        m_index = index;
        const bool content = m_palette.m_contentMode && !m_palette.m_offersFolder;
        m_name->setVisible(!content);
        if (content) {
            if (index < m_palette.m_matches.size()) {
                const ContentMatch &match = m_palette.m_matches[index];
                m_folder->setText(m_palette.placeOf(match) + ":" + std::to_string(match.row.line + 1));
                setToolTip(match.path.string());
            }
        } else if (m_palette.m_offersFolder) {
            m_name->setText(tr("Open Folder…"));
            m_folder->setText("");
        } else if (index < m_palette.m_hits.size()) {
            const editor::FileHit &hit = m_palette.m_hits[index];
            const std::filesystem::path relative(hit.relative);
            m_name->setText(relative.filename().string());
            m_folder->setText(relative.parent_path().string());
            setToolTip(hit.path.string());
        }
        place();
        requestPaint();
    }

    bool acceptsPointer() const override { return true; }

protected:
    void layout() override { place(); }

    void paint(ui::Painter &painter) override
    {
        const bool selected = static_cast<int>(m_index) == m_palette.m_selected;
        if (selected)
            painter.drawRoundedRect({m_palette.edge(), kRowInset, std::max(0.0, geometry().width - 2 * m_palette.edge()),
                                     std::max(0.0, geometry().height - 2 * kRowInset)},
                                    {ui::Theme::current().mediumRadius, 0, ui::Corners::Circular},
                                    ui::Theme::current().highlight);
        if (m_palette.m_contentMode && !m_palette.m_offersFolder && m_index < m_palette.m_matches.size())
            paintCode(painter, m_palette.m_matches[m_index], selected);
    }

    void pointerPress(const ui::PointerEvent &) override {}

    void pointerRelease(const ui::PointerEvent &event) override
    {
        const bool inside = event.position.x >= 0 && event.position.y >= 0
            && event.position.x < geometry().width && event.position.y < geometry().height;
        if (event.button != ui::MouseButton::Left || !inside)
            return;
        const bool again = m_palette.m_selected == static_cast<int>(m_index);
        const auto now = std::chrono::steady_clock::now();
        const bool twice = again && now - m_clicked < std::chrono::milliseconds{400};
        m_clicked = now;
        m_palette.select(static_cast<int>(m_index));
        // Con contenido, un clic solo elige y enseña; el doble clic abre.
        if (!m_palette.m_contentMode || m_palette.m_offersFolder || twice)
            m_palette.accept();
    }

private:
    /// El código de la coincidencia, con las apariciones marcadas, hasta donde empieza la ruta.
    void paintCode(ui::Painter &painter, const ContentMatch &match, bool selected)
    {
        const editor::ContentRow &row = match.row;
        const ui::TextLayoutMode mode = window() ? window()->textLayoutMode() : ui::TextLayoutMode{};
        // La sangría no aporta en una lista y empujaría el texto fuera de la fila.
        const int first = match.column() - row.snippetStart;
        int skip = 0;
        while (skip < first && skip < static_cast<int>(row.snippet.size())
               && (row.snippet[skip] == ' ' || row.snippet[skip] == '\t'))
            ++skip;
        const std::string prefix = row.snippetStart > 0 ? "…" : "";
        const EditorTheme theme = EditorTheme::current();
        const ui::Color text = selected ? ui::Theme::current().highlightedText : theme.text;
        const int shown = static_cast<int>(row.snippet.size()) - skip;
        std::vector<editor::SyntaxSpan> spans;
        // Sobre el color de acento todo el texto va en blanco.
        for (editor::SyntaxSpan span : row.spans) {
            const int from = std::max(span.start - row.snippetStart - skip, 0);
            const int to = std::min(span.start + span.length - row.snippetStart - skip, shown);
            if (!selected && from < to)
                spans.push_back({static_cast<int>(prefix.size()) + from, to - from, span.style});
        }
        const double zoom = m_palette.zoom();
        CodeLayout code(prefix + row.snippet.substr(skip), mode, zoom, spans, text);
        const double x = m_palette.edge() + kTextPadding;
        const double line = CodeLayout::lineHeight(mode, zoom);
        const double top = (geometry().height - line) / 2;
        painter.save();
        painter.clip({x, 0, std::max(0.0, m_folder->geometry().x - 10 - x), geometry().height});
        std::vector<ui::RectF> marked;
        for (const auto &[start, end] : row.ranges) {
            const int from = std::max(start - row.snippetStart - skip, 0);
            const int to = std::min(end - row.snippetStart - skip, shown);
            if (from >= to)
                continue;
            const double left = code.cursorToX(prefix.size() + from);
            const double right = code.cursorToX(prefix.size() + to);
            marked.push_back({x + left, top + 2, right - left, line - 4});
            painter.fillRect(marked.back(), theme.matchMark);
        }
        code.draw(painter, {x, top});
        // Encima de la marca, el mismo texto de un solo color.
        CodeLayout ink(prefix + row.snippet.substr(skip), mode, zoom, {}, EditorTheme::matchInk());
        for (const ui::RectF &rect : marked) {
            painter.save();
            painter.clip(rect);
            ink.draw(painter, {x, top});
            painter.restore();
        }
        painter.restore();
    }

    void placeContent()
    {
        const ui::Theme &theme = ui::Theme::current();
        const bool selected = static_cast<int>(m_index) == m_palette.m_selected;
        m_folder->setColor(selected ? theme.highlightedText.withAlpha(0.8) : theme.disabledText);
        const double width = geometry().width;
        const double edge = m_palette.edge() + kTextPadding;
        const double height = m_folder->sizeHint().height;
        const double pathWidth = std::min(m_folder->sizeHint().width, std::max(0.0, width - edge * 2) * 0.4);
        m_folder->setGeometry({width - edge - pathWidth, (geometry().height - height) / 2, pathWidth, height});
    }

    void place()
    {
        if (m_palette.m_contentMode && !m_palette.m_offersFolder) {
            placeContent();
            return;
        }
        const ui::Theme &theme = ui::Theme::current();
        const bool selected = static_cast<int>(m_index) == m_palette.m_selected;
        m_name->setColor(selected ? theme.highlightedText : theme.text);
        m_folder->setColor(selected ? theme.highlightedText.withAlpha(0.8) : theme.disabledText);
        const double width = geometry().width;
        const double height = geometry().height;
        const double x = m_palette.edge() + kTextPadding;
        const double nameHeight = m_name->sizeHint().height;
        const double nameWidth = std::min(m_name->sizeHint().width, std::max(0.0, width - x * 2));
        m_name->setGeometry({x, (height - nameHeight) / 2, nameWidth, nameHeight});
        const double folderX = x + nameWidth + 10;
        const double folderHeight = m_folder->sizeHint().height;
        m_folder->setGeometry({folderX, (height - folderHeight) / 2, std::max(0.0, width - folderX - x), folderHeight});
    }

    FilePalette &m_palette;
    std::chrono::steady_clock::time_point m_clicked;
    ui::Label *m_name;
    ui::Label *m_folder;
    std::size_t m_index = 0;
};

FilePalette::FilePalette(editor::Workspace &workspace)
    : m_workspace(workspace)
{
    setName("editor:palette");
    m_field = addChild<Field>(*this);
    m_field->setName("editor:paletteQuery");
    m_field->onTextChanged = [this] {
        // En «Buscar en archivos» escribe el otro campo.
        if (!m_contentMode)
            updateQuery(m_field->text());
    };

    // Varias líneas, como lo que se puede seleccionar en el texto.
    m_contentField = addChild<SearchArea>("search", tr("Search"));
    m_contentField->setEditorName("editor:paletteContent");
    m_contentField->setVisible(false);
    m_contentField->onTextChanged = [this] {
        if (m_contentMode)
            updateQuery(m_contentField->text());
    };
    m_contentField->onKey = [this](const ui::KeyEvent &event) {
        // Alt+Intro añade una línea: lo hace el propio campo.
        if (m_replaceMode && event.key == ui::key::Tab) {
            m_replaceField->focus();
            return true;
        }
        return !(event.modifiers & ui::AltModifier) && handleKey(event);
    };
    m_replaceField = addChild<SearchArea>("editor-pencil", tr("Replace"));
    m_replaceField->setEditorName("editor:paletteReplace");
    m_replaceField->setVisible(false);
    m_replaceField->onKey = [this](const ui::KeyEvent &event) {
        if (event.key == ui::key::Tab) {
            m_contentField->focus();
            return true;
        }
        if (event.modifiers & ui::AltModifier)
            return false;
        if (event.key == ui::key::Return || event.key == ui::key::KeypadEnter) {
            replaceSelected();
            return true;
        }
        return handleKey(event);
    };
    m_replaceField->onHeightChange = m_contentField->onHeightChange = [this] {
        requestLayout();
        relayout();
    };
    m_replaceAllButton = addChild<ui::DialogButton>(tr("Replace All"), false);
    m_replaceAllButton->setName("editor:paletteReplaceAll");
    m_replaceAllButton->onClicked = [this] { replaceAll(); };
    m_replaceButton = addChild<ui::DialogButton>(tr("Replace"), true);
    m_replaceButton->setName("editor:paletteReplaceOne");
    m_replaceButton->onClicked = [this] { replaceSelected(); };
    m_replaceAllButton->setVisible(false);
    m_replaceButton->setVisible(false);

    m_list = addChild<ui::ListView>();
    m_list->setName("editor:paletteList");
    m_list->setRowHeight(kRow);
    // Sin barra de desplazamiento, como en macOS: la rueda y las flechas desplazan igual.
    m_list->setVerticalBarPolicy(ui::ScrollView::BarPolicy::AlwaysOff);
    m_list->createItem = [this]() -> std::unique_ptr<ui::View> { return std::make_unique<Row>(*this); };
    m_list->bindItem = [](ui::View *item, std::size_t index) { static_cast<Row *>(item)->bind(index); };

    m_statusLabel = addChild<ui::Label>("");
    m_statusLabel->setName("editor:paletteStatus");
    m_statusLabel->setElide(ui::Label::Elide::Right);
    m_statusMeasure = addChild<ui::Label>("");
    m_statusMeasure->setFontSize(11);
    m_statusMeasure->setVisible(false);
    m_lineTitle = addChild<ui::Label>(tr("Go to Line:Column"));
    m_lineTitle->setName("editor:paletteLineTitle");
    m_lineTitle->setWeight(700);
    m_lineCaption = addChild<ui::Label>(tr("Line and column"));
    m_lineCancel = addChild<ui::Button>(tr("Cancel"));
    m_lineCancel->onClicked = [this] { close(); };
    m_lineAccept = addChild<ui::Button>(tr("OK"));
    m_lineAccept->setName("editor:paletteLineAccept");
    m_lineAccept->onClicked = [this] { accept(); };
    for (ui::View *view : std::initializer_list<ui::View *>{m_lineTitle, m_lineCaption, m_lineCancel, m_lineAccept})
        view->setVisible(false);
    m_controls = std::make_unique<ContentControls>(*this, *m_contentField);
    for (ui::Label **label : {&m_emptyTitle, &m_emptyHeading, &m_emptyDetail}) {
        *label = addChild<ui::Label>("");
        (*label)->setVisible(false);
    }
    m_emptyTitle->setName("editor:paletteEmpty");
    m_folderLink = addChild<Pill>(tr("Open Folder…"));
    m_folderLink->setName("editor:paletteLink");
    m_folderLink->setLink();
    m_folderLink->setVisible(false);
    m_folderLink->onClicked = [this] { followEmptyLink(); };
    m_headerTitle = addChild<ui::Label>("");
    m_headerTitle->setName("editor:paletteTitle");
    m_headerTitle->setWeight(700);
    m_headerTitle->setVisible(false);
    m_spinner = addChild<Spinner>();
    m_controls->onChange = [this] { optionsChanged(); };
    m_controls->onKey = [this](const ui::KeyEvent &event) { return handleKey(event); };
    m_controls->onDefaultDirectory = [this] { return proposedDirectory(); };
    m_controls->onChooseDirectory = [this] {
        if (onChooseDirectory)
            onChooseDirectory([this](const std::string &path) {
                if (!m_contentMode)
                    openContent({}, {}, path);
                else {
                    ContentOptions next = m_controls->options();
                    next.inDirectory = true;
                    next.directory = path;
                    m_controls->apply(next);
                }
            });
    };
    m_preview = addChild<ContentPreview>();
    m_preview->setVisible(false);
    m_preview->onEscape = [this] { close(); };
    setVisible(false);
}

FilePalette::~FilePalette()
{
    cancelTimer();
    // La ventana cierra la paleta antes de destruirse; aquí ya no se avisa a nadie.
    m_preview->onRelease = {};
    dropPreview();
    if (m_cancel)
        m_cancel->store(true);
}

std::size_t FilePalette::rowCount() const
{
    return m_offersFolder ? 1 : m_contentMode ? m_matches.size() : m_hits.size();
}

const std::string &FilePalette::status() const
{
    return m_status;
}

double FilePalette::edge() const
{
    // El borde mide al menos 1 px de pantalla: a escala 1,25 son 0,8 pt, y a 2, 1 pt.
    const double scale = window() ? window()->scale() : 1.0;
    return kEdgeGap + std::max(1.0, std::round(scale)) / scale;
}

double FilePalette::statusStrip() const
{
    return kStatusAbove + m_statusLabel->sizeHint().height + kStatusBelow;
}

double FilePalette::preferredHeight(double available) const
{
    const double field = m_field->sizeHint().height;
    // Sin carpetas no hay nada que contar: queda solo el margen.
    const double strip = m_offersFolder && !m_contentMode ? edge() : statusStrip();
    const double fixed = edge() + field + kListGap + strip;
    const double scale = window() ? window()->scale() : 1.0;
    if (m_contentMode) {
        const std::size_t shown = std::min(rowCount(), kContentRows);
        // Al reemplazar el pie está siempre: lleva los botones.
        // El pie solo lleva los botones de reemplazar; el recuento va en la cabecera.
        const bool footer = m_replaceMode;
        const double foot = kReplaceFooter;
        double total = fixedContentHeight();
        if (m_empty) {
            total += kEmptyZone + (m_replaceMode ? foot : 0);
        } else if (shown == 0) {
            // El aire de abajo ya lo pone la última fila de controles.
            total += footer ? foot : 0;
        } else {
            total += static_cast<double>(shown) * contentRowHeight();
            total += (footer ? kGap : kTightGap) + ContentPreview::kHeader + kPreviewLines * contentRowHeight();
            total += footer ? foot : kTightGap;
        }
        return std::round(total * scale) / scale;
    }
    if (m_lineMode) {
        const double line = kLineHeight;
        return std::round(line * scale) / scale;
    }
    const auto fitting = static_cast<std::size_t>(std::max(0.0, available - fixed) / kRow);
    const std::size_t limit = std::min(std::max(fitting, kMinimumRows), kVisibleRows);
    const std::size_t rows = std::min(rowCount(), limit);
    // En píxeles físicos enteros: con un alto fraccionario el borde inferior se difumina.
    const double height = rows == 0 ? edge() + field + kEmptyGap + strip : fixed + static_cast<double>(rows) * kRow;
    return std::round(height * scale) / scale;
}

void FilePalette::layout()
{
    const double width = geometry().width;
    const double field = m_field->sizeHint().height;
    if (m_contentMode) {
        layoutContent();
        return;
    }
    if (m_lineMode) {
        layoutLine();
        return;
    }
    m_field->setGeometry({edge(), edge(), std::max(0.0, width - edge() * 2), field});
    const double listTop = edge() + field + kListGap;
    const double strip = m_offersFolder ? edge() : statusStrip();
    m_list->setVisible(rowCount() > 0);
    m_list->setGeometry({0, listTop, width, std::max(0.0, geometry().height - listTop - strip)});
    const double label = m_statusLabel->sizeHint().height;
    // En la misma columna que los nombres de archivo.
    const double x = edge() + kTextPadding;
    m_statusLabel->setGeometry({x, geometry().height - kStatusBelow - label, std::max(0.0, width - x * 2), label});
    m_statusLabel->setColor(ui::Theme::current().disabledText);
}

void FilePalette::layoutLine()
{
    const double width = geometry().width;
    const ui::SizeF title = m_lineTitle->sizeHint();
    m_lineTitle->setGeometry({kLineMargin, 14, std::max(0.0, width - 2 * kLineMargin), title.height});
    const ui::SizeF caption = m_lineCaption->sizeHint();
    constexpr double kTop = 42;
    m_lineCaption->setGeometry({kLineMargin, kTop + std::round((kLineRow - caption.height) / 2), caption.width,
                                caption.height});
    const double left = kLineMargin + caption.width + 8;
    m_field->setGeometry({left, kTop, std::max(0.0, width - kLineMargin - left), kLineRow});
    m_list->setVisible(false);
    double right = width - 10;
    for (ui::Button *button : {m_lineAccept, m_lineCancel}) {
        right -= kLineButton;
        button->setGeometry({right, geometry().height - 8 - kLineRow, kLineButton, kLineRow});
        right -= 6;
    }
}

// Opaca y con filo, para que se distinga del texto que queda debajo.
void FilePalette::paint(ui::Painter &painter)
{
    const ui::Theme &theme = ui::Theme::current();
    painter.drawRoundedRect(localRect(), {theme.mediumRadius * 1.5, 0, ui::Corners::Circular},
                            theme.background, 1, ui::color(ui::ColorId::HeaderSeparator));
}

void FilePalette::open()
{
    cancelTimer();
    leaveContentMode();
    leaveLineMode();
    m_lineOnly = false;
    m_currentLine.clear();
    setVisible(true);
    m_field->setText("");
    cancelTimer();
    startSearch("");
    focusField();
}

void FilePalette::startSearch(const std::string &query)
{
    m_query = query;
    m_hits.clear();
    m_selected = -1;
    m_offersFolder = m_workspace.roots().empty();
    if (m_offersFolder) {
        m_status.clear();
        select(0);
    } else {
        m_status = tr("Indexing folders…");
        ensureIndex();
        startStep();
    }
    m_statusLabel->setText(m_status);
    m_statusLabel->setVisible(!m_offersFolder);
    m_list->setRowCount(rowCount());
    m_list->reload();
    relayout();
}

void FilePalette::openLine()
{
    cancelTimer();
    leaveContentMode();
    leaveLineMode();
    m_lineOnly = true;
    setVisible(true);
    // El cambio del texto entra en el modo de línea.
    m_currentLine = onCurrentLine ? onCurrentLine() : "";
    m_field->setText(m_currentLine);
    updateQuery(m_currentLine);
    focusField();
    // Todo seleccionado: lo que se escriba sustituye la posición actual.
    m_field->select(0, m_currentLine.size());
}

void FilePalette::leaveLineMode()
{
    if (m_lineMode && onLinePreview)
        onLinePreview(std::nullopt);
    m_lineMode = false;
    m_field->setPlain(false);
    m_field->setError("");
    for (ui::View *view : std::initializer_list<ui::View *>{m_lineTitle, m_lineCaption, m_lineCancel, m_lineAccept})
        view->setVisible(false);
}

void FilePalette::showLine(const std::string &query)
{
    using Status = editor::LineTarget::Status;
    m_lineQuery = query;
    // Sin cambiar el destino del cursor no hay nada que mostrar: la vista se queda donde estaba.
    const bool unchanged = query == m_currentLine;
    const auto target = unchanged ? editor::LineTarget{Status::Incomplete}
        : onLineTarget ? onLineTarget(query) : editor::LineTarget{};
    m_status = target.status == Status::NoSuchLine ? std::string(tr("That line does not exist"))
        : target.status == Status::BadFormat ? std::string(tr("Type line or line:column"))
                                              : std::string();
    if (onLinePreview) {
        // Con «25:» se sigue viendo la 25; sin número o con un error, la vista vuelve.
        if (target.status == Status::Ok)
            onLinePreview(target.position);
        else if (!m_status.empty() || query.empty() || query == ":" || unchanged)
            onLinePreview(std::nullopt);
    }
    m_statusLabel->setText(m_status);
    m_statusLabel->setVisible(false);
    m_field->setError(m_status);
    m_lineAccept->setEnabled(m_status.empty());
    relayout();
}

void FilePalette::relayout()
{
    requestLayout();
    if (ui::View *container = parent())
        container->requestLayout();
    if (onRelayout)
        onRelayout();
}

double FilePalette::fullHeight(double available) const
{
    if (m_lineOnly || m_lineMode)
        return preferredHeight(available);
    const double scale = window() ? window()->textLayoutMode().scale : 1.0;
    const double total = headerHeight() + kGap + SearchArea::kHeight + kGap + kScopeRow + kGap
        + (kContentRows + kPreviewLines) * contentRowHeight() + kGap + ContentPreview::kHeader + kFooter
        + (m_replaceMode ? SearchArea::kHeight + kGap + kReplaceFooter - kFooter : 0);
    return std::round(total * scale) / scale;
}

FilePalette::Focus FilePalette::focusedPart() const
{
    if (focusedPreview())
        return Focus::Preview;
    return m_replaceMode && m_replaceField->hasInputFocus() ? Focus::Replace : Focus::Query;
}

void FilePalette::restoreFocus(Focus part)
{
    if (part == Focus::Preview)
        m_preview->canvas()->setFocus();
    else if (part == Focus::Replace)
        m_replaceField->restoreFocus();
    else if (m_contentMode)
        m_contentField->restoreFocus();
    else
        m_field->setFocus();
}

void FilePalette::focusField()
{
    if (onRelayout)
        onRelayout();
    if (m_contentMode)
        m_contentField->focus();
    else
        m_field->setFocus();
}

void FilePalette::close(bool restoreFocus)
{
    cancelTimer();
    clearErrors();
    leaveContentMode();
    leaveLineMode();
    // Los tramos futuros se pausan; el que está en vuelo termina y su respuesta se descarta.
    if (m_cancel)
        m_cancel->store(true);
    setVisible(false);
    relayout();
    if (restoreFocus && onRestoreFocus)
        onRestoreFocus();
}

void FilePalette::updateQuery(const std::string &query)
{
    cancelTimer();
    if (m_contentMode) {
        scheduleContentSearch(query);
        return;
    }
    // Pedir una línea es inmediato: no hay nada que recorrer.
    if (m_lineOnly) {
        if (!m_lineMode) {
            m_lineMode = true;
            m_field->setPlain(true);
            for (ui::View *view : std::initializer_list<ui::View *>{m_lineTitle, m_lineCaption, m_lineCancel,
                     m_lineAccept})
                view->setVisible(true);
            if (m_cancel)
                m_cancel->store(true);
            m_offersFolder = false;
            m_hits.clear();
            m_selected = -1;
            m_list->setRowCount(0);
            m_list->reload();
        }
        showLine(query);
        return;
    }
    m_timer = cutefish::base::EventLoop::current()->startTimer(kDebounce, false, [this, query] {
        m_timer = -1;
        m_query = query;
        startStep();
    });
}

void FilePalette::cancelTimer()
{
    if (m_timer >= 0)
        cutefish::base::EventLoop::current()->stopTimer(std::exchange(m_timer, -1));
}

void FilePalette::select(int row)
{
    const int count = static_cast<int>(rowCount());
    m_selected = count == 0 ? -1 : std::clamp(row, 0, count - 1);
    m_list->reload();
    if (m_selected >= 0)
        m_list->scrollToRow(static_cast<std::size_t>(m_selected));
    if (m_contentMode)
        schedulePreview();
}

void FilePalette::moveSelection(int delta)
{
    if (rowCount() == 0)
        return;
    select(m_selected < 0 ? 0 : m_selected + delta);
}

void FilePalette::accept()
{
    if (m_contentMode) {
        acceptContent();
        return;
    }
    if (m_lineMode) {
        // Enter sin escribir nada solo cierra: no quita los demás cursores.
        if (m_lineQuery == m_currentLine) {
            close();
            return;
        }
        const auto target = onLineTarget ? onLineTarget(m_lineQuery) : editor::LineTarget{};
        if (target.status != editor::LineTarget::Status::Ok)
            return;
        // El destino se confirma sin devolver antes la vista.
        m_lineMode = false;
        leaveLineMode();
        close();
        if (onLineAccept)
            onLineAccept(target.position);
        return;
    }
    if (m_offersFolder) {
        close();
        if (onAddFolder)
            onAddFolder();
        return;
    }
    if (m_selected < 0 || m_selected >= static_cast<int>(m_hits.size()))
        return;
    const std::filesystem::path path = m_hits[m_selected].path;
    std::error_code ec;
    // El índice puede conservar un archivo que ya no existe.
    if (!std::filesystem::is_regular_file(path, ec)) {
        m_status = i18n::format(tr("“{name}” no longer exists"), {{"name", path.filename().string()}});
        m_statusLabel->setText(m_status);
        return;
    }
    close();
    if (onOpenFile)
        onOpenFile(path.string());
}

void FilePalette::ensureIndex()
{
    const std::uint64_t revision = m_workspace.revision();
    if (m_index && revision == m_indexRevision)
        return;
    // Un tramo en vuelo conserva su índice viejo y su respuesta se descarta.
    m_index = std::make_shared<editor::FileIndex>();
    m_index->start(m_workspace.roots());
    m_indexRevision = revision;
    m_indexComplete = false;
    m_busy = false;
}

void FilePalette::startStep()
{
    if (m_busy || !isOpen() || m_offersFolder || m_lineMode)
        return;
    m_busy = true;
    m_cancel = std::make_shared<std::atomic_bool>(false);
    m_job = cutefish::base::runInThread(
        [index = m_index, query = m_query, cancel = m_cancel]() {
            Step step{index, query, {}, false};
            // Recorrido y consulta en el mismo hilo: nadie más toca el índice mientras tanto.
            step.complete = index->advance(kDirectoriesPerStep, *cancel);
            step.hits = index->top(query, kLimit);
            return step;
        },
        [this](Step step) { finishStep(std::move(step)); });
}

void FilePalette::finishStep(Step step)
{
    // Las raíces cambiaron y este índice ya es otro: no se entrega nada.
    if (step.index != m_index)
        return;
    m_busy = false;
    m_indexComplete = step.complete;
    if (!isOpen() || m_lineMode)
        return;
    if (m_workspace.revision() != m_indexRevision) {
        ensureIndex();
        startStep();
        return;
    }
    if (step.query == m_query)
        showHits(std::move(step.hits));
    // Queda por recorrer, o llegó otra consulta mientras tanto.
    if (!m_indexComplete || step.query != m_query)
        startStep();
}

void FilePalette::showHits(std::vector<editor::FileHit> hits)
{
    m_hits = std::move(hits);
    m_status = !m_indexComplete ? std::string(tr("Indexing folders…")) : m_hits.empty() ? std::string(tr("No results"))
                                                                          : i18n::trn("1 file", "{n} files", m_hits.size());
    m_statusLabel->setText(m_status);
    m_list->setRowCount(m_hits.size());
    select(0);
    relayout();
}

std::string FilePalette::query() const
{
    return m_contentMode ? m_contentField->text() : m_field->text();
}

void FilePalette::openContent(std::optional<std::string> query, std::string notice, std::string directory,
                              bool replace)
{
    cancelTimer();
    const std::string selection = query ? *query : onSelectedText ? onSelectedText() : std::string();
    leaveContentMode();
    leaveLineMode();
    if (m_cancel)
        m_cancel->store(true);
    m_lineOnly = false;
    m_currentLine.clear();
    m_hits.clear();
    m_selected = -1;
    const std::optional<bool> chosen = ContentControls::chosenInDirectory();
    m_options.inDirectory = chosen.value_or(m_workspace.roots().empty());
    if (!directory.empty()) {
        m_options.inDirectory = true;
        m_options.directory = std::move(directory);
    } else if (m_options.inDirectory && (!chosen || m_options.directory.empty())) {
        m_options.directory = proposedDirectory();
    }
    m_controls->show(m_options);
    m_controls->setVisible(true);
    m_offersFolder = false;
    m_contentMode = true;
    m_headerTitle->setText(replace ? tr("Replace in Files") : tr("Find in Files"));
    m_headerTitle->setVisible(true);
    m_field->setVisible(false);
    m_contentField->setVisible(true);
    m_replaceMode = replace;
    m_replaceField->setVisible(replace);
    m_replaceButton->setVisible(replace);
    m_replaceAllButton->setVisible(replace);
    updateReplaceButtons();
    setVisible(true);
    if (onRelayout)
        onRelayout();
    // Ya colocada: el alto de fila depende de la escala de su ventana.
    m_list->setRowHeight(contentRowHeight());
    const std::string text = selection.empty() ? m_lastQuery : selection;
    // Una expresión regular no cruza líneas: con varias seleccionadas se busca el texto tal cual.
    if (selection.find('\n') != std::string::npos && m_options.regex) {
        m_options.regex = false;
        m_controls->show(m_options);
    }
    m_contentField->setText(text);
    cancelTimer();
    m_restore = text == m_lastQuery && !m_lastPath.empty();
    m_notice = std::move(notice);
    m_status.clear();
    m_statusLabel->setText(m_status);
    m_list->setRowCount(rowCount());
    select(0);
    focusField();
    startContentSearch();
    loadExtensions();
    relayout();
}

std::string FilePalette::proposedDirectory() const
{
    const std::filesystem::path current = onCurrentPath ? onCurrentPath() : std::string();
    for (const auto &root : m_workspace.roots()) {
        const std::filesystem::path below = current.lexically_relative(root);
        if (!below.empty() && below.begin()->string() != "..")
            return root.string();
    }
    return m_workspace.roots().empty() ? std::string() : m_workspace.roots().front().string();
}

void FilePalette::loadExtensions()
{
    if (!m_contentMode)
        return;
    const ContentOptions options = m_controls->options();
    std::vector<std::filesystem::path> roots = m_workspace.roots();
    if (options.inDirectory) {
        std::error_code ec;
        // Mientras la carpeta escrita no exista se conserva la lista anterior.
        if (!std::filesystem::is_directory(options.directory, ec))
            return;
        roots = {options.directory};
    }
    const std::string key = std::to_string(m_workspace.revision()) + " " + (options.inDirectory ? options.directory : "");
    if (key == m_extensionsKey)
        return;
    m_extensionsKey = key;
    m_extensionsJob = cutefish::base::runInThread(
        [roots] {
            const std::atomic_bool never{false};
            return editor::fileExtensions(roots, never);
        },
        [this](std::vector<std::string> found) { m_controls->maskItems = std::move(found); });
}

void FilePalette::showEmpty(const std::string &title, EmptyLink link, bool nothingFound)
{
    m_empty = !title.empty();
    m_emptyLink = link;
    const ContentOptions &options = m_controls->options();
    std::vector<std::string> used;
    if (nothingFound) {
        if (options.caseSensitive)
            used.push_back(tr("Match case"));
        if (options.wholeWords)
            used.push_back(tr("Words"));
        if (options.regex)
            used.push_back(tr("Regex"));
        if (options.maskEnabled && !options.mask.empty())
            used.push_back(tr("File mask"));
    }
    std::string names;
    for (std::size_t i = 0; i < used.size(); ++i)
        names += (i == 0 ? "" : i + 1 == used.size() ? " & " : ", ") + used[i];
    // Con una sola opción va todo en el encabezado, en singular.
    const bool single = used.size() == 1;
    m_emptyTitle->setText(title);
    m_emptyHeading->setText(used.empty() ? std::string()
        : single ? i18n::format(tr("Search option used: {name}"), {{"name", names}})
                 : std::string(tr("Search options used:")));
    m_emptyDetail->setText(single ? std::string() : names);
    m_controls->clearButton->setText(single ? tr("Clear option") : tr("Clear all options"));
    for (ui::View *view : std::initializer_list<ui::View *>{m_emptyTitle, m_emptyHeading, m_emptyDetail})
        view->setVisible(m_empty);
    m_controls->clearButton->setVisible(m_empty && !used.empty());
    m_folderLink->setText(link == EmptyLink::ChooseFolder ? tr("Choose Folder…") : tr("Open Folder…"));
    m_folderLink->setVisible(m_empty && link != EmptyLink::None);
}

void FilePalette::followEmptyLink()
{
    if (m_emptyLink == EmptyLink::OpenFolder) {
        close();
        if (onAddFolder)
            onAddFolder();
    } else if (m_emptyLink == EmptyLink::ChooseFolder && m_controls->onChooseDirectory) {
        m_controls->onChooseDirectory();
    }
}

void FilePalette::setSearching(bool searching)
{
    m_spinner->setActive(searching);
    requestLayout();
}

void FilePalette::leaveContentMode()
{
    if (!m_contentMode)
        return;
    m_lastQuery = m_contentField->text();
    m_lastPath.clear();
    if (m_selected >= 0 && m_selected < static_cast<int>(m_matches.size())) {
        m_lastPath = m_matches[m_selected].path;
        m_lastLine = m_matches[m_selected].row.line;
    }
    endCounting();
    m_content.reset();
    cancelTimer();
    setSearching(false);
    m_headerTitle->setVisible(false);
    m_statusLabel->setFontSize(0);
    m_statusLabel->setToolTip({});
    m_options = m_controls->options();
    m_controls->setVisible(false);
    showEmpty("");
    clearErrors();
    m_replaceMode = false;
    m_pendingRow = -1;
    m_replaceField->setVisible(false);
    m_replaceButton->setVisible(false);
    m_replaceAllButton->setVisible(false);
    dropPreview();
    m_preview->setVisible(false);
    m_matches.clear();
    m_selected = -1;
    m_stale = false;
    m_restore = false;
    m_notice.clear();
    m_contentMode = false;
    m_contentField->setVisible(false);
    m_field->setVisible(true);
    m_list->setRowHeight(kRow);
    m_list->setRowCount(0);
}

void FilePalette::scheduleContentSearch(const std::string &query)
{
    if (m_contentField->text() != query) {
        m_contentField->setText(query);
        cancelTimer();
    }
    m_restore = false;
    m_notice.clear();
    m_stale = true;
    m_searched = false;
    updateReplaceButtons();
    endCounting();
    m_content.reset();
    setSearching(false);
    // Sin texto no hay nada que esperar.
    if (query.empty()) {
        startContentSearch();
        return;
    }
    m_timer = cutefish::base::EventLoop::current()->startTimer(kContentDebounce, false, [this] {
        m_timer = -1;
        startContentSearch();
    });
}

void FilePalette::startContentSearch()
{
    endCounting();
    m_content.reset();
    m_searched = false;
    m_found = 0;
    setSearching(false);
    updateReplaceButtons();
    if (!m_contentMode)
        return;
    const std::string text = m_contentField->text();
    const ContentOptions options = m_controls->options();
    m_contentRevision = m_workspace.revision();
    // Un error: la zona de resultados queda libre y el motivo va junto al campo que lo causa.
    const auto fail = [this](const std::string &message) {
        m_status = message;
        m_statusLabel->setText(m_status);
        showEmpty("");
        m_empty = true;
        showMatches({}, 0);
    };
    std::string badFolder;
    std::filesystem::path directory;
    if (options.inDirectory) {
        std::error_code ec;
        std::string path = options.directory;
        if (const char *home = std::getenv("HOME"); home && path.starts_with("~"))
            path.replace(0, 1, home);
        directory = std::filesystem::canonical(path, ec);
        if (!path.empty() && (ec || !std::filesystem::is_directory(directory, ec)))
            badFolder = tr("That folder does not exist");
    }
    const std::string badMask = options.maskEnabled && options.mask.find(';') != std::string::npos
        ? std::string(tr("Separate masks with commas")) : std::string();
    m_controls->directoryField->setError(badFolder);
    m_controls->maskField->setError(badMask);
    if (!badFolder.empty() || !badMask.empty()) {
        fail(badFolder.empty() ? badMask : badFolder);
        return;
    }
    // Sin carpeta escrita no hay dónde buscar, pero tampoco un error que señalar.
    const bool noDirectory = options.inDirectory && options.directory.empty();
    const bool noRoots = !options.inDirectory && m_workspace.roots().empty();
    const EmptyLink link = noRoots ? EmptyLink::OpenFolder
        : noDirectory ? EmptyLink::ChooseFolder : EmptyLink::None;
    if (text.empty() || link != EmptyLink::None) {
        m_contentField->setError("");
        m_status.clear();
        m_statusLabel->setText(m_status);
        showEmpty(text.empty() ? std::string(tr("Type search query to find in files"))
                      : noRoots ? std::string(tr("No folders open")) : std::string(tr("No folder selected")),
                  link);
        showMatches({}, 0);
        return;
    }
    editor::FileSearch::Request request;
    request.roots = options.inDirectory ? std::vector<std::filesystem::path>{directory} : m_workspace.roots();
    request.pattern = text;
    request.options.caseSensitive = options.caseSensitive;
    request.options.wholeWords = options.wholeWords;
    request.options.regularExpression = options.regex;
    if (options.maskEnabled)
        request.mask = options.mask;
    if (onUnsavedTexts)
        request.unsaved = onUnsavedTexts();
    request.pauseAtMaxRows = true;
    // Las filas anteriores se quedan hasta tener algo que poner: sin parpadeo al escribir.
    auto fresh = std::make_shared<bool>(true);
    m_content = std::make_unique<ContentSearch>(std::move(request), [this, fresh](std::vector<ContentMatch> found,
                                                                                  const editor::ContentTotals &totals,
                                                                                  bool done, bool paused) {
        // Las carpetas cambiaron a media búsqueda: se repite.
        if (m_workspace.revision() != m_contentRevision) {
            startContentSearch();
            return;
        }
        const bool settled = done || paused;
        if (settled) {
            setSearching(false);
            m_searched = true;
            m_found = totals.matches;
        }
        const std::string counted = done || totals.matches > 0 ? contentSummary(totals, paused) : std::string();
        // Sin nada que contar todavía, se queda el recuento de las filas que siguen a la vista.
        if (!counted.empty() || done || m_matches.empty()) {
            m_status = m_notice.empty() ? counted : counted.empty() ? m_notice : m_notice + " · " + counted;
            m_statusLabel->setText(m_status);
            m_fullCount = m_status;
            const std::string brief = counted.empty() ? counted : contentSummary(totals, paused, true);
            m_briefCount = m_notice.empty() ? brief : brief.empty() ? m_notice : m_notice + " · " + brief;
        }
        const bool none = done && totals.matches == 0;
        if (*fresh) {
            // Las filas anteriores se quedan hasta tener algo que poner.
            if (settled || !found.empty()) {
                *fresh = false;
                showEmpty(none ? std::string(tr("Nothing found.")) : std::string(), EmptyLink::None, none);
                showMatches(std::move(found), 0);
            }
        } else if (none) {
            showEmpty(tr("Nothing found."), EmptyLink::None, true);
            showMatches({}, 0);
        } else if (!found.empty()) {
            const std::size_t from = m_matches.size();
            showMatches(std::move(found), from);
        }
        updateReplaceButtons();
        relayout();
        if (m_counting && onCountUpdate) {
            const std::string unsaved = tr("The files open in tabs with unsaved changes.");
            if (done) {
                const std::size_t files = m_content->files().size();
                onCountUpdate(i18n::format(tr("Replace {matches} in {files}?"),
                                  {{"matches", i18n::trn("1 match", "{n} matches", m_found)},
                                   {"files", i18n::trn("1 file", "{n} files", files)}})
                                  + "\n" + i18n::format(tr("All matches, not only the {n} listed."),
                                                        {{"n", std::to_string(m_matches.size())}})
                                  + "\n" + unsaved, true);
            } else {
                onCountUpdate(std::string(tr("Counting matches")) + "\n"
                                  + i18n::format(tr("{found} so far…"), {{"found", contentSummary(totals)}})
                                  + "\n" + unsaved, false);
            }
        }
    });
    if (!m_content->valid()) {
        m_content.reset();
        const std::string reason = !options.regex ? tr("No results")
            : text.find('\n') != std::string::npos ? tr("Regular expressions can't span lines")
                                                  : tr("Invalid regular expression");
        m_contentField->setError(options.regex ? reason : std::string());
        fail(reason);
        return;
    }
    m_contentField->setError("");
    // Las filas anteriores y su recuento se quedan; sin ellas se dice que está buscando.
    if (m_matches.empty()) {
        m_status.clear();
        m_statusLabel->setText(m_status);
        showEmpty(tr("Searching…"));
        showMatches({}, 0);
    }
    setSearching(true);
    m_content->start();
}

void FilePalette::showMatches(std::vector<ContentMatch> matches, std::size_t from)
{
    if (from == 0) {
        m_matches = std::move(matches);
        m_stale = false;
        const int last = static_cast<int>(m_matches.size()) - 1;
        m_selected = m_matches.empty() ? -1 : std::clamp(m_pendingRow, 0, last);
        if (!m_matches.empty())
            m_pendingRow = -1;
    } else {
        std::move(matches.begin(), matches.end(), std::back_inserter(m_matches));
    }
    m_list->setRowCount(rowCount());
    bool restored = false;
    for (std::size_t i = from; m_restore && i < m_matches.size(); ++i) {
        if (m_matches[i].path != m_lastPath || m_matches[i].row.line != m_lastLine)
            continue;
        m_restore = false;
        restored = true;
        m_selected = static_cast<int>(i);
    }
    m_list->reload();
    if (m_selected >= 0 && (from == 0 || restored))
        m_list->scrollToRow(static_cast<std::size_t>(m_selected));
    if (from == 0 || restored)
        schedulePreview();
    relayout();
}

void FilePalette::hideErrors()
{
    m_contentField->error().hide();
    m_controls->maskField->error().hide();
    m_controls->directoryField->error().hide();
    m_field->error().hide();
}

void FilePalette::restoreErrors()
{
    m_contentField->error().restore();
    m_controls->maskField->error().restore();
    m_controls->directoryField->error().restore();
    m_field->error().restore();
}

void FilePalette::clearErrors()
{
    m_contentField->setError("");
    m_controls->maskField->setError("");
    m_controls->directoryField->setError("");
    m_field->setError("");
}

std::string FilePalette::fieldError() const
{
    for (const FieldError *error : {&m_contentField->error(), &m_controls->maskField->error(),
             &m_controls->directoryField->error(), &m_field->error()})
        if (!error->message().empty())
            return error->message();
    return {};
}

void FilePalette::setReplacement(const std::string &text)
{
    m_replaceField->setText(text);
}

void FilePalette::updateReplaceButtons()
{
    const bool ready = m_replaceMode && !m_replacing && !m_stale && m_searched && m_found > 0;
    m_replaceAllButton->setEnabled(ready);
    m_replaceButton->setEnabled(ready && !m_matches.empty());
}

FilePalette::ReplaceOrder FilePalette::replaceOrder(std::optional<ContentMatch> only) const
{
    const ContentOptions &used = m_controls->options();
    ReplaceOrder order;
    order.files = only ? std::vector<std::filesystem::path>{only->path} : m_content->files();
    order.query = m_contentField->text();
    order.text = m_replaceField->text();
    order.options = {used.caseSensitive, used.wholeWords, used.regex};
    order.only = std::move(only);
    order.previewed = m_preview->document();
    return order;
}

void FilePalette::replaceSelected()
{
    if (!m_replaceButton->isEnabled() || m_selected < 0 || m_selected >= static_cast<int>(m_matches.size()))
        return;
    m_pendingRow = m_selected;
    replace(m_matches[m_selected]);
}

void FilePalette::replaceAll()
{
    if (!m_replaceAllButton->isEnabled() || !m_content)
        return;
    if (m_content->isPaused()) {
        // Las carpetas cambiaron durante la pausa: lo contado ya no vale.
        if (m_workspace.revision() != m_contentRevision)
            startContentSearch();
        else
            countAndReplace();
        return;
    }
    if (!onConfirmReplace)
        return;
    const std::size_t files = m_content->files().size();
    const std::string question = i18n::format(tr("Replace {matches} in {files}?"),
        {{"matches", i18n::trn("1 match", "{n} matches", m_found)}, {"files", i18n::trn("1 file", "{n} files", files)}});
    onConfirmReplace(question, [this] {
        if (m_replaceAllButton->isEnabled())
            replace({});
    });
}

// La búsqueda paró con las filas llenas: se sigue hasta el final, a la vista, antes de poder confirmar.
void FilePalette::countAndReplace()
{
    if (!onCountStart || m_counting)
        return;
    m_counting = true;
    const int token = ++m_countToken;
    onCountStart(
        [this, token] {
            if (token != m_countToken)
                return;
            m_counting = false;
            if (m_replaceAllButton->isEnabled())
                replace({});
        },
        [this, token] {
            if (token != m_countToken)
                return;
            // Cancelar solo detiene la cuenta.
            m_counting = false;
            if (m_content)
                m_content->pause();
            setSearching(false);
        });
    // Con otra pregunta ya abierta se da por cancelada en el acto.
    if (!m_counting)
        return;
    setSearching(true);
    m_content->resume();
}

void FilePalette::endCounting()
{
    if (!std::exchange(m_counting, false))
        return;
    ++m_countToken;
    if (onCountEnd)
        onCountEnd();
}

void FilePalette::replace(std::optional<ContentMatch> only)
{
    if (!onReplace || !m_content)
        return;
    const bool all = !only;
    ReplaceOrder order = replaceOrder(std::move(only));
    m_replacing = true;
    updateReplaceButtons();
    onReplace(std::move(order), [this, all](std::size_t count, std::vector<std::filesystem::path> failed) {
        m_replacing = false;
        if (!failed.empty() && onReport) {
            std::string list;
            for (std::size_t i = 0; i < std::min<std::size_t>(failed.size(), 10); ++i)
                list += failed[i].string() + "\n";
            onReport(tr("Could not replace in some files"), list);
        }
        if (!isOpen() || !m_replaceMode) {
            updateReplaceButtons();
            return;
        }
        // Todo cambiado: no queda nada que mostrar. Con fallos, la búsqueda dice en cuáles sigue.
        if (all && failed.empty() && count > 0) {
            close();
            return;
        }
        dropPreview();
        startContentSearch();
    });
}

void FilePalette::acceptContent()
{
    if (m_emptyLink == EmptyLink::OpenFolder) {
        followEmptyLink();
        return;
    }
    if (m_stale || m_selected < 0 || m_selected >= static_cast<int>(m_matches.size()))
        return;
    const ContentMatch match = m_matches[m_selected];
    const std::string text = m_contentField->text();
    const bool edited = m_preview->edited(match.path);
    close();
    if (onOpenMatch)
        onOpenMatch(match, text, edited);
}

bool FilePalette::handleKey(const ui::KeyEvent &event)
{
    if (event.key == ui::key::Down || event.key == ui::key::Up)
        moveSelection(event.key == ui::key::Down ? 1 : -1);
    else if (event.key == ui::key::Return || event.key == ui::key::KeypadEnter)
        accept();
    else if (event.key == ui::key::Escape)
        close();
    else
        return false;
    return true;
}

void FilePalette::optionsChanged()
{
    if (!m_contentMode)
        return;
    m_options = m_controls->options();
    m_list->setRowCount(rowCount());
    m_list->reload();
    scheduleContentSearch(m_contentField->text());
    loadExtensions();
    requestLayout();
    relayout();
}

std::string FilePalette::placeOf(const ContentMatch &match) const
{
    // Con varias carpetas, el nombre de la suya distingue dos rutas iguales.
    if (m_workspace.roots().size() <= 1 || m_controls->options().inDirectory)
        return match.relative;
    std::filesystem::path root = match.path;
    const std::filesystem::path below(match.relative);
    for (auto part = below.begin(); part != below.end(); ++part)
        root = root.parent_path();
    return root.filename().string() + "/" + match.relative;
}

double FilePalette::contentRowHeight() const
{
    const ui::TextLayoutMode mode = window() ? window()->textLayoutMode() : ui::TextLayoutMode{};
    return CodeLayout::lineHeight(mode, zoom());
}

std::optional<editor::DocumentId> FilePalette::focusedPreview() const
{
    if (m_contentMode && m_preview->document() != 0 && m_preview->canvas()->hasFocus())
        return m_preview->document();
    return std::nullopt;
}

double FilePalette::fixedContentHeight() const
{
    return headerHeight() + kGap + m_contentField->preferredHeight() + kGap + kScopeRow + kGap
        + (m_replaceMode ? m_replaceField->preferredHeight() + kGap : 0);
}

// El margen de arriba, a la vista, y la máscara.
double FilePalette::headerHeight() const
{
    return edge() + kScopeRow;
}

void FilePalette::layoutHeader()
{
    const double width = geometry().width;
    const double middle = edge() + kScopeRow / 2;
    ContentControls &c = *m_controls;
    constexpr double kMaskWidth = 160;
    c.maskField->setGeometry({width - edge() - kMaskWidth, edge(), kMaskWidth, kScopeRow});
    const ui::SizeF check = c.maskCheck->sizeHint();
    c.maskCheck->setGeometry({width - edge() - kMaskWidth - 8 - check.width, middle - check.height / 2,
                              check.width, check.height});
    const ui::SizeF title = m_headerTitle->sizeHint();
    const double x = edge() + kTextPadding;
    m_headerTitle->setGeometry({x, std::round(middle - title.height / 2), title.width, title.height});
    double left = x + title.width + 10;
    // Sin resultados o con un error no hay nada que contar.
    const bool counted = !m_empty && !m_status.empty();
    m_statusLabel->setVisible(counted);
    if (counted) {
        // La letra pequeña del Mac: con la normal el recuento no cabe junto a la máscara.
        m_statusLabel->setFontSize(11);
        const double text = m_statusLabel->sizeHint().height;
        const double room = c.maskCheck->geometry().x - 8 - left - (m_spinner->isActive() ? Spinner::kSize + 6 : 0);
        m_statusMeasure->setText(m_status);
        const bool brief = m_status == m_fullCount && m_statusMeasure->sizeHint().width > room;
        m_statusLabel->setText(brief ? m_briefCount : m_status);
        const double wide = std::clamp(m_statusLabel->sizeHint().width, 0.0, std::max(0.0, room));
        m_statusLabel->setGeometry({left, std::round(middle - text / 2), wide, text});
        m_statusLabel->setColor(ui::Theme::current().disabledText);
        m_statusLabel->setToolTip(brief || m_statusLabel->sizeHint().width > wide ? m_status : std::string());
        left += wide + 6;
    }
    m_spinner->setGeometry({left, std::round(middle - Spinner::kSize / 2), Spinner::kSize, Spinner::kSize});
}

void FilePalette::layoutContent()
{
    const double width = geometry().width;
    const double fieldHeight = m_contentField->preferredHeight();
    ContentControls &c = *m_controls;
    double top = headerHeight() + kGap;
    m_contentField->setGeometry({edge(), top, std::max(0.0, width - 2 * edge()), fieldHeight});
    top += fieldHeight + kGap;
    if (m_replaceMode) {
        const double replaceHeight = m_replaceField->preferredHeight();
        m_replaceField->setGeometry({edge(), top, std::max(0.0, width - 2 * edge()), replaceHeight});
        top += replaceHeight + kGap;
    }
    double buttonsLeft = width - edge();
    for (ui::DialogButton *button : {m_replaceButton, m_replaceAllButton}) {
        const double wide = button->sizeHint().width;
        buttonsLeft -= wide;
        button->setGeometry({buttonsLeft, geometry().height - 8 - kReplaceButton, wide, kReplaceButton});
        buttonsLeft -= 8;
    }
    // El ámbito y, a su derecha, la carpeta elegida.
    double left = edge();
    for (Pill *pill : {c.projectButton, c.directoryButton}) {
        const double wide = pill->sizeHint().width;
        pill->setGeometry({left, top, wide, kScopeRow});
        left += wide + 4;
    }
    const bool inDirectory = c.options().inDirectory;
    c.directoryField->setVisible(inDirectory);
    if (inDirectory)
        c.directoryField->setGeometry({left + 4, top, std::max(0.0, width - edge() - left - 4), kScopeRow});
    top += kScopeRow + kGap;
    layoutHeader();

    if (m_empty) {
        m_list->setVisible(false);
        m_preview->setVisible(false);
        std::vector<ui::View *> lines;
        for (ui::View *view : std::initializer_list<ui::View *>{m_emptyTitle, m_emptyHeading, m_emptyDetail,
                 c.clearButton, m_folderLink}) {
            const bool link = view == c.clearButton || view == m_folderLink;
            if (view->isVisible() && (link || !static_cast<ui::Label *>(view)->text().empty()))
                lines.push_back(view);
        }
        constexpr double kLine = 22;
        double y = top + std::round((kEmptyZone - kLine * static_cast<double>(lines.size())) / 2);
        m_emptyTitle->setColor(ui::Theme::current().disabledText);
        m_emptyHeading->setColor(ui::Theme::current().disabledText);
        m_emptyDetail->setColor(ui::Theme::current().disabledText);
        for (ui::View *view : lines) {
            const ui::SizeF size = view->sizeHint();
            const double wide = std::min(size.width, width - 2 * edge());
            view->setGeometry({std::round((width - wide) / 2), y, wide, size.height});
            y += kLine;
        }
        return;
    }

    const double height = static_cast<double>(std::min(rowCount(), kContentRows)) * contentRowHeight();
    m_list->setVisible(height > 0);
    m_list->setGeometry({0, top, width, height});
    // La fila elegida puede haber quedado fuera.
    if (m_selected >= 0 && height > 0)
        m_list->scrollToRow(static_cast<std::size_t>(m_selected));

    const bool footer = m_replaceMode;
    const double bottom = footer ? kReplaceFooter : kTightGap;
    const double previewTop = top + height + (footer ? kGap : kTightGap);
    m_preview->setVisible(height > 0);
    m_preview->setGeometry({1, previewTop, std::max(0.0, width - 2),
                            std::max(0.0, geometry().height - previewTop - bottom)});
}

void FilePalette::dropPreview()
{
    if (m_previewTimer >= 0)
        cutefish::base::EventLoop::current()->stopTimer(std::exchange(m_previewTimer, -1));
    ++m_previewToken;
    if (m_preview)
        m_preview->reset();
}

void FilePalette::schedulePreview()
{
    if (m_previewTimer >= 0)
        cutefish::base::EventLoop::current()->stopTimer(std::exchange(m_previewTimer, -1));
    ++m_previewToken;
    if (!m_contentMode || m_offersFolder || m_selected < 0 || m_selected >= static_cast<int>(m_matches.size())) {
        // Mientras se vuelve a buscar no se toca lo que se ve.
        if (!m_stale)
            m_preview->clear();
        return;
    }
    m_previewTimer = cutefish::base::EventLoop::current()->startTimer(kPreviewDelay, false, [this] {
        m_previewTimer = -1;
        loadPreview();
    });
}

void FilePalette::loadPreview()
{
    if (m_selected < 0 || m_selected >= static_cast<int>(m_matches.size()))
        return;
    const ContentMatch match = m_matches[m_selected];
    if (m_preview->document() != 0 && m_preview->path() == match.path) {
        showPreview(m_preview->document(), match);
        return;
    }
    if (!onLoadPreview)
        return;
    const auto current = [this, alive = std::weak_ptr<bool>(m_alive), token = m_previewToken] {
        return !alive.expired() && token == m_previewToken && m_contentMode;
    };
    onLoadPreview(match.path, current, [this, match](editor::DocumentId document) {
        if (document == 0)
            m_preview->clear();
        else
            showPreview(document, match);
    });
}

void FilePalette::showPreview(editor::DocumentId document, const ContentMatch &match)
{
    m_preview->show(document, match, placeOf(match), m_matches, zoom());
}
