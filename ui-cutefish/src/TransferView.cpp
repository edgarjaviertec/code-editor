#include "TransferView.h"

#include "SearchArea.h"
#include "base/event_loop.h"
#include "base/i18n.h"
#include "ui/color_provider.h"
#include "ui/label.h"
#include "ui/painter.h"
#include "ui/path.h"
#include "ui/theme.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <utility>

namespace ui = cutefish::ui;
namespace i18n = cutefish::i18n;
using i18n::tr;

namespace {

constexpr double kRing = 16;
constexpr double kStroke = 4;
/// Por debajo, el nombre del archivo ya no se lee: queda el avance del lote.
constexpr double kNarrow = 180;

}

/// Anillo grueso del color del texto. Sin total conocido, un arco que gira.
class TransferView::Ring final : public ui::View {
public:
    ~Ring() override { spin(false); }

    void show(std::optional<double> fraction, bool active)
    {
        m_fraction = fraction;
        spin(active && !fraction);
        requestPaint();
    }

protected:
    void paint(ui::Painter &painter) override
    {
        const ui::Color text = ui::Theme::current().text;
        const ui::RectF circle{kStroke / 2, kStroke / 2, kRing - kStroke, kRing - kStroke};
        ui::Path track;
        track.arcTo(circle, 0, 360);
        painter.strokePath(track, text.withAlpha(0.18), kStroke, ui::LineCap::Butt);
        const double sweep = 360 * m_fraction.value_or(0.25);
        if (sweep <= 0)
            return;
        ui::Path arc;
        arc.arcTo(circle, 90 - m_turn, -sweep);
        painter.strokePath(arc, text, kStroke, ui::LineCap::Butt);
    }

private:
    void spin(bool active)
    {
        if (active == (m_timer >= 0))
            return;
        if (!active) {
            cutefish::base::EventLoop::current()->stopTimer(std::exchange(m_timer, -1));
            return;
        }
        m_timer = cutefish::base::EventLoop::current()->startTimer(std::chrono::milliseconds{33}, true, [this] {
            m_turn = std::fmod(m_turn + 12, 360);
            requestPaint();
        });
    }

    std::optional<double> m_fraction;
    double m_turn = 0;
    int m_timer = -1;
};

namespace {

std::string formatBytes(std::uint64_t bytes)
{
    char size[32];
    if (bytes < 1000)
        std::snprintf(size, sizeof size, "%llu B", static_cast<unsigned long long>(bytes));
    else if (bytes < 1000 * 1000)
        std::snprintf(size, sizeof size, "%.0f kB", bytes / 1e3);
    else if (bytes < 1000 * 1000 * 1000)
        std::snprintf(size, sizeof size, "%.1f MB", bytes / 1e6);
    else
        std::snprintf(size, sizeof size, "%.2f GB", bytes / 1e9);
    return size;
}

std::string title(const TransferProgress &progress)
{
    if (progress.cancelling)
        return tr("Canceling…");
    return i18n::format(progress.upload ? tr("Uploading {name}") : tr("Downloading {name}"),
                        {{"name", progress.name}});
}

}

TransferView::TransferView(Place place)
    : m_place(place)
    , m_ring(addChild<Ring>())
    , m_title(addChild<ui::Label>())
    , m_detail(addChild<ui::Label>())
    , m_cancel(addChild<ClearButton>([this] {
        if (onCancel)
            onCancel();
    }))
{
    setName("transfer");
    m_cancel->setToolTip(tr("Cancel"));
    m_title->setFontSize(place == Place::Sidebar ? 11.5 : 12);
    if (place == Place::Sidebar)
        m_title->setWeight(600);
    m_title->setElide(ui::Label::Elide::Middle);
    m_detail->setFontSize(10.5);
    m_detail->setColor(ui::ColorId::DisabledText);
    m_detail->setElide(ui::Label::Elide::Right);
    setVisible(false);
}

void TransferView::show(const std::optional<TransferProgress> &progress)
{
    if (progress == m_progress)
        return;
    m_progress = progress;
    setVisible(progress.has_value());
    std::optional<double> fraction;
    if (progress && progress->total > 0)
        fraction = static_cast<double>(std::min(progress->done, progress->total)) / progress->total;
    m_ring->show(fraction, progress.has_value());
    if (!progress)
        return;
    m_cancel->setVisible(!progress->cancelling);
    // La versión mínima no dice qué archivo va ni en qué sentido: lo dice la ayuda.
    setToolTip(m_place == Place::Status ? title(*progress) : std::string());
    updateText();
    requestLayout();
    requestPaint();
}

void TransferView::updateText()
{
    if (!m_progress)
        return;
    const TransferProgress &progress = *m_progress;
    const std::string batch = i18n::format(tr("{file} of {count}"), {{"file", std::to_string(progress.file)},
                                                                     {"count", std::to_string(progress.count)}});
    std::string first, second;
    if (progress.cancelling) {
        first = title(progress);
    } else if (m_place == Place::Status) {
        first = std::to_string(progress.file) + "/" + std::to_string(progress.count);
    } else {
        const std::string size = progress.total > 0
            ? i18n::format(tr("{done} of {total}"),
                           {{"done", formatBytes(progress.done)}, {"total", formatBytes(progress.total)}})
            : formatBytes(progress.done);
        if (geometry().width < kNarrow) {
            first = batch;
        } else {
            first = title(progress);
            second = batch + " · " + size;
        }
    }
    m_title->setText(first);
    m_detail->setText(second);
    m_title->setVisible(!first.empty());
    m_detail->setVisible(!second.empty());
}

ui::SizeF TransferView::sizeHint() const
{
    if (m_place == Place::Sidebar)
        return {0, kSidebarHeight};
    double width = kRing;
    if (m_title->isVisible())
        width += 8 + std::ceil(m_title->sizeHint().width);
    if (m_cancel->isVisible())
        width += 6 + m_cancel->sizeHint().width;
    return {width, 22};
}

void TransferView::layout()
{
    updateText();
    const double width = geometry().width;
    const double height = geometry().height;
    const bool sidebar = m_place == Place::Sidebar;
    const double margin = sidebar ? 10 : 0;
    m_ring->setGeometry({margin, std::round((height - kRing) / 2), kRing, kRing});
    const double left = margin + kRing + (sidebar ? 6 : 8);
    double right = width - (sidebar ? 6 : 0);
    if (m_cancel->isVisible()) {
        const ui::SizeF button = m_cancel->sizeHint();
        const double x = sidebar                  ? right - button.width
            : m_title->isVisible()                ? left + std::ceil(m_title->sizeHint().width) + 6
                                                  : margin + kRing + 6;
        m_cancel->setGeometry({x, std::round((height - button.height) / 2), button.width, button.height});
        right = x - (sidebar ? 2 : 6);
    }
    const double space = std::max(0.0, right - left);
    const double first = m_title->sizeHint().height;
    const double second = m_detail->isVisible() ? m_detail->sizeHint().height : 0;
    const double top = std::round((height - first - second) / 2);
    m_title->setGeometry({left, top, space, first});
    m_detail->setGeometry({left, top + first, space, second});
}

void TransferView::paint(ui::Painter &painter)
{
    if (m_place == Place::Sidebar)
        painter.fillRect({0, 0, geometry().width, 1}, ui::color(ui::ColorId::HeaderSeparator));
}
