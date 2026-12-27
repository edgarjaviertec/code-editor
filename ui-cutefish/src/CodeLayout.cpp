#include "CodeLayout.h"

#include "EditorTheme.h"
#include "ui/editable_text.h"
#include "ui/glyph_run.h"
#include "ui/theme.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <string_view>
#include <unordered_map>
#include <vector>
#include <utility>

namespace {

/// A partir de estos bytes la línea se compone en trozos: el toolkit recorre la composición entera en cada
/// consulta y la dibuja entera.
constexpr std::size_t longBytes = 4000;
constexpr std::size_t chunkBytes = 1000;

void lay(ui::TextLayout &layout, double y = 0)
{
    layout.beginLayout();
    // Sin ajuste de línea: el ancho solo tiene que ser suficiente.
    layout.createLine(1e9, {0, y});
    layout.endLayout();
}

/// La fuente de text-editor: la fija del sistema a 10 pt por el zoom, en pasos de medio punto.
ui::FontSpec editorFont(double zoom)
{
    auto font = ui::systemFixedFont();
    font.pointSize = std::max(4.0, std::round(10 * zoom * 2) / 2);
    return font;
}

double fontHeight(ui::TextLayoutMode mode, double zoom)
{
    return ui::FontMetrics(editorFont(zoom), mode.scale, mode.hinted).heightF();
}

std::vector<ui::TextFormatRange> syntaxFormats(std::span<const editor::SyntaxSpan> spans, const EditorTheme &theme)
{
    std::vector<ui::TextFormatRange> formats;
    formats.reserve(spans.size());
    for (const auto &span : spans) {
        // El índice es el estilo semántico devuelto por el motor; el cero es el texto.
        if (span.style > 0 && span.style < std::size(theme.styles)) {
            formats.push_back({static_cast<std::size_t>(span.start), static_cast<std::size_t>(span.length),
                               theme.styles[span.style]});
        }
    }
    return formats;
}

}

struct CodeLayout::Data {
    struct Piece {
        std::size_t start;
        std::size_t length;
        double x;
        double width;
        /// El texto y sus intervalos: lo que decide la composición.
        std::string source;
        std::shared_ptr<ui::TextLayout> layout;
        /// Los grafemas del trozo; se calculan al primer clic o ajuste y sirven para los siguientes.
        mutable std::shared_ptr<ui::EditableText> graphemes = {};
    };
    /// Lo que comparten todos los trozos: fuente, escala, tabulación y color.
    std::string style;
    std::string text;
    std::vector<Piece> pieces;
    double width = 0;
    double wrapWidth = 0;
    std::vector<int> rowStarts;

    /// El trozo que tiene la columna.
    const Piece &at(std::size_t column) const
    {
        const auto next = std::partition_point(pieces.begin() + 1, pieces.end(),
                                               [&](const Piece &piece) { return piece.start <= column; });
        return *(next - 1);
    }
};

CodeLayout::CodeLayout(std::string text, ui::TextLayoutMode mode, double zoom,
                       std::span<const editor::SyntaxSpan> spans, std::optional<ui::Color> color, int tabSize)
{
    const EditorTheme theme = EditorTheme::current();
    const ui::Color ink = color.value_or(theme.text);
    const std::vector<ui::TextFormatRange> formats = syntaxFormats(spans, theme);
    const double tab = tabSize * digitWidth(mode, zoom);
    const double inset = lineInset(mode, zoom);

    // Las últimas líneas largas compuestas: cada parpadeo del cursor las vuelve a pedir.
    struct Entry {
        std::string key;
        std::shared_ptr<Data> data;
    };
    static std::vector<Entry> recent;
    const bool isLong = text.size() > longBytes;
    const auto append = [](std::string &to, const auto &value) {
        to.append(reinterpret_cast<const char *>(&value), sizeof value);
    };
    const auto appendColor = [&](std::string &to, const ui::Color &value) {
        append(to, value.r), append(to, value.g), append(to, value.b), append(to, value.a);
    };
    std::string style;
    std::string key;
    // Lo que no cambió respecto a la versión anterior de la línea no se vuelve a componer.
    std::shared_ptr<Data> previous;
    std::unordered_map<std::string_view, const Data::Piece *> reusable;
    std::vector<std::size_t> cuts;
    if (isLong) {
        append(style, mode.scale);
        append(style, mode.hinted);
        append(style, zoom);
        append(style, tab);
        appendColor(style, ink);
        key = style;
        for (const auto &format : formats) {
            append(key, format.start), append(key, format.length);
            appendColor(key, *format.color);
        }
        for (const Entry &entry : recent) {
            if (entry.data->style != style)
                continue;
            if (entry.key == key && entry.data->text == text) {
                m_data = entry.data;
                return;
            }
            if (!previous)
                previous = entry.data;
        }
    }
    if (previous) {
        // Se conservan los cortes de antes y después de lo editado.
        const std::string &old = previous->text;
        const std::size_t shared = std::min(old.size(), text.size());
        std::size_t prefix = 0;
        while (prefix < shared && old[prefix] == text[prefix])
            ++prefix;
        std::size_t suffix = 0;
        while (suffix < shared - prefix && old[old.size() - 1 - suffix] == text[text.size() - 1 - suffix])
            ++suffix;
        for (const auto &piece : previous->pieces) {
            reusable.emplace(piece.source, &piece);
            if (piece.start <= prefix)
                cuts.push_back(piece.start);
            else if (piece.start >= old.size() - suffix)
                cuts.push_back(piece.start + text.size() - old.size());
        }
    }

    m_data = std::make_shared<Data>();
    m_data->style = style;
    const auto font = editorFont(zoom);
    std::size_t first = 0;
    const auto add = [&](std::size_t start, std::size_t length, double x) {
        std::string piece = isLong ? text.substr(start, length) : std::move(text);
        std::vector<ui::TextFormatRange> own;
        // Los intervalos vienen ordenados y sin solaparse: solo pasan los que tocan el trozo.
        while (first < formats.size() && formats[first].start + formats[first].length <= start)
            ++first;
        for (std::size_t i = first; i < formats.size() && formats[i].start < start + length; ++i) {
            ui::TextFormatRange format = formats[i];
            const std::size_t from = std::max(format.start, start);
            format.length = std::min(format.start + format.length, start + length) - from;
            format.start = from - start;
            own.push_back(format);
        }
        std::string source;
        std::shared_ptr<ui::TextLayout> layout;
        std::shared_ptr<ui::EditableText> graphemes;
        if (isLong) {
            source = piece;
            for (const auto &format : own) {
                append(source, format.start), append(source, format.length);
                appendColor(source, *format.color);
            }
            if (const auto found = reusable.find(source); found != reusable.end()) {
                layout = found->second->layout;
                graphemes = found->second->graphemes;
            }
        }
        if (!layout) {
            layout = std::make_shared<ui::TextLayout>(std::move(piece), font, mode.scale, mode.hinted);
            // Sin ajuste de línea, como text-editor: cambia el reparto de los avances.
            layout->setWrap(ui::TextLayout::Wrap::None);
            layout->setTabStopDistance(tab);
            layout->setDefaultColor(ink);
            if (!own.empty())
                layout->setFormats(std::move(own));
            lay(*layout, inset);
        }
        const double width = layout->lineCount() ? layout->lineAt(0).naturalTextWidth : 0;
        m_data->width = x + width;
        m_data->pieces.push_back({start, length, x, width, std::move(source), std::move(layout),
                                  std::move(graphemes)});
    };

    if (!isLong) {
        const std::size_t size = text.size();
        add(0, size, 0);
        return;
    }
    // Las tabulaciones separan trozos y se colocan aquí: en un trozo se medirían desde su principio.
    std::size_t start = 0;
    double x = 0;
    while (true) {
        std::size_t end = std::min(text.find('\t', start), text.size());
        const auto cut = std::upper_bound(cuts.begin(), cuts.end(), start);
        if (cut != cuts.end())
            end = std::min(end, *cut);
        if (end - start > chunkBytes) {
            end = start + chunkBytes;
            // No parte un carácter.
            while (end > start + 1 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80)
                --end;
        }
        add(start, end - start, x);
        x = m_data->width;
        if (end >= text.size())
            break;
        if (text[end] == '\t') {
            x = (std::floor(x / tab + 1e-9) + 1) * tab;
            ++end;
        }
        start = end;
        m_data->width = x;
        if (start >= text.size()) {
            add(start, 0, x);
            break;
        }
    }
    m_data->text = std::move(text);
    recent.insert(recent.begin(), Entry{std::move(key), m_data});
    if (recent.size() > 4)
        recent.pop_back();
}

double CodeLayout::lineHeight(ui::TextLayoutMode mode, double zoom)
{
    return std::ceil(fontHeight(mode, zoom) * 1.4 * mode.scale) / mode.scale;
}

double CodeLayout::lineInset(ui::TextLayoutMode mode, double zoom)
{
    return std::round((lineHeight(mode, zoom) - fontHeight(mode, zoom)) / 2 * mode.scale) / mode.scale;
}

double CodeLayout::digitWidth(ui::TextLayoutMode mode, double zoom)
{
    return ui::FontMetrics(editorFont(zoom), mode.scale, mode.hinted).horizontalAdvanceF("0");
}

double CodeLayout::width() const
{
    return m_data->width;
}

double CodeLayout::cursorToX(std::size_t column) const
{
    const Data::Piece &piece = m_data->at(column);
    if (!piece.layout->lineCount())
        return piece.x;
    return piece.x + piece.layout->cursorToX(0, std::min(column - piece.start, piece.length));
}

std::size_t CodeLayout::xToCursor(double x) const
{
    const auto &pieces = m_data->pieces;
    const auto next = std::partition_point(pieces.begin() + 1, pieces.end(),
                                           [&](const Data::Piece &piece) { return piece.x <= x; });
    const Data::Piece &piece = *(next - 1);
    // En el hueco de una tabulación, el borde más cercano.
    if (next != pieces.end() && x > piece.x + piece.width && next->start > piece.start + piece.length)
        return x - (piece.x + piece.width) < next->x - x ? piece.start + piece.length : next->start;
    if (!piece.layout->lineCount())
        return piece.start;
    if (!piece.graphemes) {
        piece.graphemes = std::make_shared<ui::EditableText>();
        piece.graphemes->setText(piece.layout->text());
    }
    return piece.start + piece.graphemes->snapped(piece.layout->xToCursor(0, x - piece.x));
}

void CodeLayout::draw(ui::Painter &painter, ui::PointF origin)
{
    const ui::RectF clip = painter.clipBounds();
    for (auto &piece : m_data->pieces) {
        const double left = origin.x + piece.x;
        // Un margen para lo que un glifo sobresalga de su avance.
        constexpr double overhang = 32;
        if (m_data->pieces.size() > 1
            && (left + piece.width + overhang < clip.x || left - overhang > clip.x + clip.width))
            continue;
        piece.layout->draw(painter, {left, origin.y});
    }
}

const std::vector<int> *CodeLayout::rowStarts(double wrapWidth) const
{
    return m_data->wrapWidth == wrapWidth ? &m_data->rowStarts : nullptr;
}

void CodeLayout::keepRowStarts(double wrapWidth, const std::vector<int> &starts) const
{
    if (m_data->pieces.size() < 2)
        return;
    m_data->wrapWidth = wrapWidth;
    m_data->rowStarts = starts;
}
