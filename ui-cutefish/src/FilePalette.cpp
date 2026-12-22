#include "FilePalette.h"

#include "base/i18n.h"
#include "base/event_loop.h"
#include "ui/color_provider.h"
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
#include <filesystem>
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

}

/// El campo reparte flechas, Enter y Escape a la paleta.
class FilePalette::Field final : public ui::SearchField {
public:
    explicit Field(FilePalette &palette) : ui::SearchField(tr("Go to File")), m_palette(palette) {}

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
    // Solo la píldora de relleno: sin borde ni anillo de foco (decisión del usuario, como en macOS).
    // SearchField::paint los dibujaría siempre, así que se salta y se llama al de TextField.
    void paint(ui::Painter &painter) override
    {
        const ui::RectF bounds = localRect();
        painter.drawRoundedRect(bounds, {bounds.height / 2, 0, ui::Corners::Circular},
                                ui::Theme::current().text.withAlpha(0.06));
        ui::TextField::paint(painter);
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
        if (preedit().empty()) {
            if (event.key == ui::key::Down || event.key == ui::key::Up) {
                m_palette.moveSelection(event.key == ui::key::Down ? 1 : -1);
                return true;
            }
            if (event.key == ui::key::Return || event.key == ui::key::KeypadEnter) {
                m_palette.accept();
                return true;
            }
            if (event.key == ui::key::Escape) {
                m_palette.close();
                return true;
            }
        }
        return SearchField::keyPress(event);
    }

private:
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
        if (m_palette.m_offersFolder) {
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
        if (static_cast<int>(m_index) != m_palette.m_selected)
            return;
        painter.drawRoundedRect({m_palette.edge(), kRowInset, std::max(0.0, geometry().width - 2 * m_palette.edge()),
                                 std::max(0.0, geometry().height - 2 * kRowInset)},
                                {ui::Theme::current().mediumRadius, 0, ui::Corners::Circular},
                                ui::Theme::current().highlight);
    }

    void pointerPress(const ui::PointerEvent &) override {}

    void pointerRelease(const ui::PointerEvent &event) override
    {
        const bool inside = event.position.x >= 0 && event.position.y >= 0
            && event.position.x < geometry().width && event.position.y < geometry().height;
        if (event.button != ui::MouseButton::Left || !inside)
            return;
        m_palette.select(static_cast<int>(m_index));
        m_palette.accept();
    }

private:
    void place()
    {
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
    m_field->onTextChanged = [this] { updateQuery(m_field->text()); };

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
    setVisible(false);
}

FilePalette::~FilePalette()
{
    cancelTimer();
    if (m_cancel)
        m_cancel->store(true);
}

std::size_t FilePalette::rowCount() const
{
    return m_offersFolder ? 1 : m_hits.size();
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
    const double strip = statusStrip();
    const double fixed = edge() + field + kListGap + strip;
    const double scale = window() ? window()->scale() : 1.0;
    if (m_lineMode) {
        const double line = m_status.empty() ? edge() * 2 + field : edge() + field + kEmptyGap + strip;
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
    m_field->setGeometry({edge(), edge(), std::max(0.0, width - edge() * 2), field});
    const double listTop = edge() + field + kListGap;
    const double strip = statusStrip();
    m_list->setVisible(rowCount() > 0);
    m_list->setGeometry({0, listTop, width, std::max(0.0, geometry().height - listTop - strip)});
    const double label = m_statusLabel->sizeHint().height;
    // En la misma columna que los nombres de archivo.
    const double x = edge() + kTextPadding;
    m_statusLabel->setGeometry({x, geometry().height - kStatusBelow - label, std::max(0.0, width - x * 2), label});
    m_statusLabel->setColor(ui::Theme::current().disabledText);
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
    leaveLineMode();
    m_lineOnly = false;
    m_currentLine.clear();
    setVisible(true);
    m_field->setText("");
    cancelTimer();
    startSearch("");
    m_field->setFocus();
}

void FilePalette::startSearch(const std::string &query)
{
    m_query = query;
    m_hits.clear();
    m_selected = -1;
    m_offersFolder = m_workspace.roots().empty();
    if (m_offersFolder) {
        m_status = tr("No folders open");
        select(0);
    } else {
        m_status = tr("Indexing folders…");
        ensureIndex();
        startStep();
    }
    m_statusLabel->setText(m_status);
    m_statusLabel->setVisible(true);
    m_list->setRowCount(rowCount());
    m_list->reload();
    relayout();
}

void FilePalette::openLine()
{
    cancelTimer();
    leaveLineMode();
    m_lineOnly = true;
    setVisible(true);
    // El cambio del texto entra en el modo de línea.
    m_currentLine = onCurrentLine ? onCurrentLine() : "";
    m_field->setText(m_currentLine);
    updateQuery(m_currentLine);
    m_field->setFocus();
    // Todo seleccionado: lo que se escriba sustituye la posición actual.
    m_field->select(0, m_currentLine.size());
}

void FilePalette::leaveLineMode()
{
    if (m_lineMode && onLinePreview)
        onLinePreview(std::nullopt);
    m_lineMode = false;
    m_field->setPlain(false);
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
    m_statusLabel->setVisible(!m_status.empty());
    relayout();
}

void FilePalette::relayout()
{
    requestLayout();
    if (ui::View *container = parent())
        container->requestLayout();
}

void FilePalette::close(bool restoreFocus)
{
    cancelTimer();
    leaveLineMode();
    // Los tramos futuros se pausan; el que está en vuelo termina y su respuesta se descarta.
    if (m_cancel)
        m_cancel->store(true);
    setVisible(false);
    if (ui::View *container = parent())
        container->requestLayout();
    if (restoreFocus && onRestoreFocus)
        onRestoreFocus();
}

void FilePalette::updateQuery(const std::string &query)
{
    cancelTimer();
    // Pedir una línea es inmediato: no hay nada que recorrer.
    if (m_lineOnly || query.starts_with(':')) {
        if (!m_lineMode) {
            m_lineMode = true;
            m_field->setPlain(true);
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
    if (m_lineMode) {
        leaveLineMode();
        startSearch(query);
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
}

void FilePalette::moveSelection(int delta)
{
    if (rowCount() == 0)
        return;
    select(m_selected < 0 ? 0 : m_selected + delta);
}

void FilePalette::accept()
{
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
        m_field->setPlain(false);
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
    if (ui::View *container = parent())
        container->requestLayout();
}
