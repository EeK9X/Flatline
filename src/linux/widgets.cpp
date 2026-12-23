#include "linux/widgets.h"

#include <QButtonGroup>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace flatline::linux_app {

namespace {

// The focus outline shows for the keyboard only, so buttons take focus from Tab and not from a click.
void FocusOutline(QPainter& painter, const QWidget& widget) {
    if (!widget.hasFocus()) return;
    painter.setPen(QPen(TheLook().accent, 2));
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(QRectF(widget.rect()).adjusted(1, 1, -1, -1), 3, 3);
}

QFont NoteFont(QFont font) { font.setPixelSize(TheLook().Px(12)); return font; }

} // namespace

Look& TheLook() { static Look look = [] { Look l; l.Set(false, 100); return l; }(); return look; }

void Look::Set(bool lightTheme, int textPercent) {
    light = lightTheme;
    percent = textPercent;
    // The colors of the Windows app.
    page = light ? QColor(255, 255, 255) : QColor(30, 33, 39);
    surface = light ? QColor(236, 239, 243) : QColor(40, 44, 52);
    hover = light ? QColor(224, 229, 235) : QColor(50, 55, 65);
    press = light ? QColor(214, 219, 226) : QColor(34, 38, 45);
    text = light ? QColor(28, 31, 36) : QColor(238, 241, 245);
    muted = light ? QColor(88, 94, 104) : QColor(166, 174, 187);
    off = light ? QColor(138, 144, 153) : QColor(110, 117, 128);
    border = light ? QColor(128, 134, 144) : QColor(118, 127, 141);
    accent = light ? QColor(0, 95, 184) : QColor(74, 166, 255);
    fill = light ? QColor(0, 95, 184) : QColor(41, 121, 214);
    good = light ? QColor(24, 116, 60) : QColor(71, 201, 120);
    warn = light ? QColor(138, 90, 0) : QColor(245, 194, 66);
}

int Look::Px(double at100) const { return static_cast<int>(std::lround(at100 * percent / 100.0)); }

QString Look::StyleSheet() const {
    QString s = QStringLiteral(
        "QWidget { background: @page; color: @text; font-size: @14px; }"
        "QLabel, #clear { background: transparent; }"
        "QLabel[kind=\"note\"] { color: @muted; font-size: @12px; }"
        "QLabel[kind=\"muted\"] { color: @muted; }"
        "QLabel[kind=\"bold\"] { font-weight: 600; }"
        "QLabel[kind=\"good\"] { color: @good; }"
        "QLabel[kind=\"new\"] { color: @accent; }"
        "QLabel[kind=\"number\"] { font-size: @20px; font-weight: 600; }"
        "QLabel[kind=\"line\"] { background: @surface; border: 1px solid @border; border-radius: 3px; padding: @8px; }"
        "QLabel[kind=\"toast\"] { background: @text; color: @page; border-radius: 4px; padding: @7px @14px; }"
        "#panel { background: @surface; border-radius: 3px; }"
        "#warning { background: @surface; border-left: 3px solid @warn; }"
        "#dialog { border: 1px solid @border; }"
        "QPushButton { background: @surface; border: 1px solid @border; border-radius: 3px; padding: @6px @12px; }"
        "QPushButton:hover { background: @hover; } QPushButton:pressed { background: @press; }"
        "QPushButton:focus { border: 2px solid @accent; padding: @5px @11px; }"
        "QPushButton:disabled { color: @off; }"
        "QPushButton[kind=\"main\"] { background: @fill; border-color: @fill; color: white; font-weight: 600; }"
        "QPushButton[kind=\"main\"]:focus { border-color: @text; }"
        "QPushButton[kind=\"segment\"] { border-radius: 0; padding: @6px @7px; }"
        "QPushButton[kind=\"segment\"]:checked { background: @fill; border-color: @fill; color: white; font-weight: 600; }"
        "QPushButton[kind=\"segment\"]:focus { padding: @5px @6px; } QPushButton[kind=\"segment\"]:checked:focus { border-color: @text; }"
        "QPushButton[kind=\"tab\"] { background: transparent; border: none; border-bottom: 2px solid transparent; border-radius: 0; color: @muted; padding: @7px @10px; }"
        "QPushButton[kind=\"tab\"]:hover { background: @hover; }"
        "QPushButton[kind=\"tab\"]:checked { background: @surface; color: @text; font-weight: 600; border-bottom-color: @accent; }"
        "QPushButton[kind=\"tab\"]:focus { border: 2px solid @accent; padding: @5px @8px @7px @8px; }"
        "QMenu { background: @page; border: 1px solid @border; padding: 4px; }"
        "QMenu::item { padding: @7px @12px; background: transparent; } QMenu::item:selected { background: @hover; }"
        "QScrollArea { border: none; }"
        "QScrollBar:vertical { background: @page; width: 12px; margin: 0; }"
        "QScrollBar::handle:vertical { background: @border; border-radius: 4px; min-height: 28px; margin: 2px; }"
        "QScrollBar::add-line, QScrollBar::sub-line { height: 0; } QScrollBar::add-page, QScrollBar::sub-page { background: none; }");
    for (const int px : {20, 14, 12, 11, 10, 8, 7, 6, 5}) s.replace(QStringLiteral("@%1px").arg(px), QStringLiteral("%1px").arg(Px(px)));
    const std::pair<const char*, QColor> colors[]{{"@page", page}, {"@surface", surface}, {"@hover", hover}, {"@press", press},
        {"@text", text}, {"@muted", muted}, {"@off", off}, {"@border", border}, {"@accent", accent}, {"@fill", fill}, {"@good", good}, {"@warn", warn}};
    for (const auto& [name, color] : colors) s.replace(QLatin1String(name), color.name());
    return s;
}

// ---- WrapLayout ----------------------------------------------------------------------------------------------------

WrapLayout::WrapLayout(QWidget* parent, Fill fill, double gapAt100) : QLayout(parent), m_fill(fill), m_gap(gapAt100) {
    setContentsMargins(0, 0, 0, 0);
}
WrapLayout::~WrapLayout() { for (auto* item : m_items) delete item; }

QLayoutItem* WrapLayout::takeAt(int i) {
    if (i < 0 || i >= count()) return nullptr;
    auto* item = m_items[static_cast<size_t>(i)];
    m_items.erase(m_items.begin() + i);
    return item;
}

QSize WrapLayout::sizeHint() const {
    int width = 0, height = 0;
    for (const auto* item : m_items) {
        if (item->isEmpty()) continue;
        width += item->sizeHint().width() + (width ? Gap() : 0);
        height = std::max(height, item->sizeHint().height());
    }
    const auto m = contentsMargins();
    return {width + m.left() + m.right(), height + m.top() + m.bottom()};
}

QSize WrapLayout::minimumSize() const {
    QSize size;
    for (const auto* item : m_items) if (!item->isEmpty()) size = size.expandedTo(item->minimumSize());
    const auto m = contentsMargins();
    return size + QSize(m.left() + m.right(), m.top() + m.bottom());
}

int WrapLayout::Arrange(const QRect& whole, bool place) const {
    const auto margins = contentsMargins();
    const QRect area = whole.marginsRemoved(margins);
    std::vector<QLayoutItem*> shown;
    int widest = 0;
    for (auto* item : m_items) if (!item->isEmpty()) { shown.push_back(item); widest = std::max(widest, item->sizeHint().width()); }
    int y = area.y();
    for (size_t first = 0; first < shown.size();) {
        size_t end = first;
        int used = 0;
        for (; end < shown.size(); ++end) {
            const int width = (m_fill == Fill::Equal ? widest : shown[end]->sizeHint().width()) + (end > first ? Gap() : 0);
            if (end > first && used + width > area.width()) break;
            used += width;
        }
        const int n = static_cast<int>(end - first), room = std::max(0, area.width() - used);
        std::vector<int> widths;
        int height = 0;
        for (int i = 0; i < n; ++i) {
            auto* item = shown[first + static_cast<size_t>(i)];
            int width = std::min(m_fill == Fill::Equal ? widest : item->sizeHint().width(), area.width());
            if (m_fill == Fill::Stretch || m_fill == Fill::Equal) width += room * (i + 1) / n - room * i / n;
            widths.push_back(width);
            height = std::max(height, item->hasHeightForWidth() ? item->heightForWidth(width) : item->sizeHint().height());
        }
        if (place) {
            int x = area.x();
            for (int i = 0; i < n; ++i) {
                auto* item = shown[first + static_cast<size_t>(i)];
                const int own = m_fill == Fill::Ends ? std::min(height, item->sizeHint().height()) : height;
                if (m_fill == Fill::Ends && n > 1 && i == n - 1) x += room;
                item->setGeometry(QRect(x, y + (height - own) / 2, widths[static_cast<size_t>(i)], own));
                x += widths[static_cast<size_t>(i)] + Gap();
            }
        }
        y += height + (end < shown.size() ? Gap() : 0);
        first = end;
    }
    return y - area.y() + margins.top() + margins.bottom();
}

// ---- ChoiceButton --------------------------------------------------------------------------------------------------

ChoiceButton::ChoiceButton(const QString& text, const char* kind, QWidget* parent) : QPushButton(text, parent) {
    setProperty("kind", kind);
    setCheckable(true);
    setFocusPolicy(Qt::TabFocus);
}
QSize ChoiceButton::sizeHint() const {
    QFont bold = font();
    bold.setWeight(QFont::DemiBold);
    const int more = QFontMetrics(bold).horizontalAdvance(text()) - fontMetrics().horizontalAdvance(text());
    return QPushButton::sizeHint() + QSize(std::max(0, more), 0);
}

// ---- Segments ------------------------------------------------------------------------------------------------------

Segments::Segments(const QString& name, const QStringList& choices, QWidget* parent) : QWidget(parent) {
    setObjectName(name);
    auto* row = new WrapLayout(this, WrapLayout::Fill::Stretch, -1);
    auto* group = new QButtonGroup(this);
    for (const auto& choice : choices) {
        auto* button = new ChoiceButton(choice, "segment", this);
        const int index = static_cast<int>(m_buttons.size());
        connect(button, &QPushButton::clicked, this, [this, index] { if (chosen) chosen(index); });
        group->addButton(button);
        row->addWidget(button);
        m_buttons.push_back(button);
    }
}
void Segments::SetChoice(int index) { m_buttons[static_cast<size_t>(index)]->setChecked(true); }
int Segments::Choice() const {
    for (size_t i = 0; i < m_buttons.size(); ++i) if (m_buttons[i]->isChecked()) return static_cast<int>(i);
    return -1;
}

// ---- Slider --------------------------------------------------------------------------------------------------------

Slider::Slider(const QString& name, QWidget* parent) : QSlider(Qt::Horizontal, parent) {
    setObjectName(name);
    setFocusPolicy(Qt::TabFocus);
}

void Slider::MoveTo(double x) {
    const double handle = TheLook().Px(20), room = std::max(1.0, width() - handle);
    setValue(minimum() + static_cast<int>(std::lround(std::clamp((x - handle / 2) / room, 0.0, 1.0) * (maximum() - minimum()))));
}
void Slider::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    setSliderDown(true);
    MoveTo(event->position().x());
}
void Slider::mouseMoveEvent(QMouseEvent* event) { if (isSliderDown()) MoveTo(event->position().x()); }
void Slider::wheelEvent(QWheelEvent* event) { event->ignore(); }

void Slider::paintEvent(QPaintEvent*) {
    const Look& look = TheLook();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const double handle = look.Px(20), line = look.Px(4), middle = height() / 2.0;
    const double x = handle / 2 + (width() - handle) * (value() - minimum()) / std::max(1, maximum() - minimum());
    painter.fillRect(QRectF(0, middle - line / 2, width(), line), look.border);
    painter.fillRect(QRectF(0, middle - line / 2, x, line), isEnabled() ? look.accent : look.off);
    painter.setPen(QPen(hasFocus() ? look.accent : look.border, hasFocus() ? 2 : 1));
    painter.setBrush(look.surface);
    painter.drawEllipse(QPointF(x, middle), handle / 2 - 1, handle / 2 - 1);
    painter.setPen(Qt::NoPen);
    painter.setBrush(isEnabled() ? look.accent : look.off);
    painter.drawEllipse(QPointF(x, middle), look.Px(12) / 2.0, look.Px(12) / 2.0);
}

// ---- CheckRow ------------------------------------------------------------------------------------------------------

CheckRow::CheckRow(const QString& text, const QString& note, QWidget* parent) : QAbstractButton(parent), m_note(note) {
    setText(text);
    setCheckable(true);
    setFocusPolicy(Qt::TabFocus);
    QSizePolicy policy(QSizePolicy::Preferred, QSizePolicy::Minimum);
    policy.setHeightForWidth(true);
    setSizePolicy(policy);
}
int CheckRow::heightForWidth(int width) const {
    const int room = std::max(1, width - TheLook().Px(28));
    int height = QFontMetrics(font()).boundingRect(0, 0, room, 10000, Qt::TextWordWrap, text()).height();
    if (!m_note.isEmpty()) height += QFontMetrics(NoteFont(font())).boundingRect(0, 0, room, 10000, Qt::TextWordWrap, m_note).height();
    return std::max(height, TheLook().Px(18));
}
QSize CheckRow::sizeHint() const {
    const int width = TheLook().Px(28) + QFontMetrics(font()).horizontalAdvance(text()) + 2;
    return {width, heightForWidth(width)};
}
void CheckRow::paintEvent(QPaintEvent*) {
    const Look& look = TheLook();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const double side = look.Px(18);
    const QRectF box(1, 1, side - 2, side - 2);
    painter.setPen(QPen(hasFocus() ? look.text : isChecked() ? look.fill : look.border, hasFocus() ? 2 : 1));
    painter.setBrush(isChecked() ? look.fill : underMouse() ? look.hover : look.surface);
    painter.drawRoundedRect(box, 2, 2);
    if (isChecked()) {
        QPainterPath tick(QPointF(side * 0.26, side * 0.52));
        tick.lineTo(side * 0.43, side * 0.68);
        tick.lineTo(side * 0.75, side * 0.33);
        painter.setPen(QPen(Qt::white, std::max(1.5, side / 10), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);
        painter.drawPath(tick);
    }
    QRect area(look.Px(28), 0, width() - look.Px(28), height()), drawn;
    painter.setPen(look.text);
    painter.drawText(area, Qt::TextWordWrap, text(), &drawn);
    if (m_note.isEmpty()) return;
    painter.setFont(NoteFont(font()));
    painter.setPen(look.muted);
    painter.drawText(area.adjusted(0, drawn.height(), 0, 0), Qt::TextWordWrap, m_note);
}

// ---- ArrowButton ---------------------------------------------------------------------------------------------------

ArrowButton::ArrowButton(bool section, QWidget* parent) : QPushButton(parent), m_section(section) { setFocusPolicy(Qt::TabFocus); }
QSize ArrowButton::sizeHint() const {
    QFont bold = font();
    bold.setWeight(QFont::DemiBold);
    const QFontMetrics metrics(bold);
    return {metrics.horizontalAdvance(text()) + TheLook().Px(m_section ? 44 : 28), metrics.height() + TheLook().Px(14)};
}
void ArrowButton::paintEvent(QPaintEvent*) {
    const Look& look = TheLook();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(isDown() ? look.press : underMouse() ? look.hover : m_section ? look.surface : look.page);
    painter.drawRoundedRect(rect(), 3, 3);
    QFont bold = font();
    bold.setWeight(QFont::DemiBold);
    painter.setFont(bold);
    const double size = look.Px(8), middle = height() / 2.0;
    const int left = look.Px(m_section ? 32 : 5), right = look.Px(m_section ? 8 : 20);
    const QString shown = QFontMetrics(bold).elidedText(text(), Qt::ElideMiddle, width() - left - right);
    painter.setPen(look.text);
    painter.drawText(QRect(left, 0, width() - left - right, height()), Qt::AlignVCenter | Qt::AlignLeft, shown);
    const double x = m_section ? look.Px(12) : left + QFontMetrics(bold).horizontalAdvance(shown) + look.Px(6);
    QPolygonF arrow;
    if (m_section && !m_open) arrow << QPointF(x, middle - size / 2) << QPointF(x + size * 0.8, middle) << QPointF(x, middle + size / 2);
    else arrow << QPointF(x, middle - size * 0.35) << QPointF(x + size, middle - size * 0.35) << QPointF(x + size / 2, middle + size * 0.45);
    painter.setPen(Qt::NoPen);
    painter.setBrush(m_section ? look.muted : look.text);
    painter.drawPolygon(arrow);
    FocusOutline(painter, *this);
}

// ---- Graph ---------------------------------------------------------------------------------------------------------

void Graph::Set(std::vector<float> frameMs, double targetMs) {
    if (frameMs == m_frames && targetMs == m_target) return;
    m_frames = std::move(frameMs);
    m_target = targetMs;
    update();
}
void Graph::paintEvent(QPaintEvent*) {
    if (m_frames.size() < 2) return;
    const Look& look = TheLook();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    // The usual frame sits at 40% of the height; anything over 2.5 times that is cut off at the top.
    auto sorted = m_frames;
    std::nth_element(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(sorted.size() / 2), sorted.end());
    const double usual = std::max(0.1, m_target > 0 ? m_target : static_cast<double>(sorted[sorted.size() / 2]));
    const auto y = [&](double ms) { return height() - 2 - (height() - 4) * std::min(ms / (usual * 2.5), 1.0); };
    if (m_target > 0) {
        painter.setPen(QPen(look.muted, 1, Qt::DashLine));
        painter.drawLine(QPointF(0, y(m_target)), QPointF(width(), y(m_target)));
    }
    QPolygonF line;
    for (size_t i = 0; i < m_frames.size(); ++i)
        line << QPointF(static_cast<double>(i) * width() / static_cast<double>(m_frames.size() - 1), y(static_cast<double>(m_frames[i])));
    painter.setPen(QPen(look.accent, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.drawPolyline(line);
}

} // namespace flatline::linux_app
