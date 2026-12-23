// Flatline for Linux: the controls of the window, drawn to look like the ones on Windows.
#pragma once

#include <QAbstractButton>
#include <QColor>
#include <QLayout>
#include <QPushButton>
#include <QSlider>
#include <QWidget>

#include <functional>
#include <vector>

namespace flatline::linux_app {

// Colors and text size of the whole window.
struct Look {
    bool light = false;
    int percent = 100;
    QColor page, surface, hover, press, text, muted, off, border, accent, fill, good, warn;
    void Set(bool lightTheme, int textPercent);
    int Px(double at100) const;      // A length at the chosen text size.
    QString StyleSheet() const;
};
Look& TheLook();

// Places items in a row and goes on in the next one when they don't fit.
class WrapLayout : public QLayout {
public:
    enum class Fill { None, Stretch, Equal, Ends };   // Ends: the first item left, the last one right.
    WrapLayout(QWidget* parent, Fill fill, double gapAt100);
    ~WrapLayout() override;
    void addItem(QLayoutItem* item) override { m_items.push_back(item); }
    int count() const override { return static_cast<int>(m_items.size()); }
    QLayoutItem* itemAt(int i) const override { return i >= 0 && i < count() ? m_items[static_cast<size_t>(i)] : nullptr; }
    QLayoutItem* takeAt(int i) override;
    Qt::Orientations expandingDirections() const override { return {}; }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override { return Arrange(QRect(0, 0, width, 0), false); }
    void setGeometry(const QRect& area) override { QLayout::setGeometry(area); Arrange(area, true); }
    QSize sizeHint() const override;
    QSize minimumSize() const override;
private:
    int Arrange(const QRect& whole, bool place) const;
    int Gap() const { return m_gap < 0 ? -1 : TheLook().Px(m_gap); }
    std::vector<QLayoutItem*> m_items;
    Fill m_fill;
    double m_gap;
};

// A button that is bold while it is the chosen one, and wide enough for that.
class ChoiceButton : public QPushButton {
public:
    ChoiceButton(const QString& text, const char* kind, QWidget* parent);
    QSize sizeHint() const override;
};

// One choice out of a few, side by side.
class Segments : public QWidget {
public:
    Segments(const QString& name, const QStringList& choices, QWidget* parent);
    void SetChoice(int index);
    int Choice() const;
    std::function<void(int)> chosen;     // By the user only.
private:
    std::vector<QPushButton*> m_buttons;
};

// A plain line with a round handle.
class Slider : public QSlider {
public:
    explicit Slider(const QString& name, QWidget* parent);
    QSize sizeHint() const override { return {TheLook().Px(120), TheLook().Px(24)}; }
    QSize minimumSizeHint() const override { return {TheLook().Px(60), TheLook().Px(24)}; }
protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent*) override { setSliderDown(false); }
    void wheelEvent(QWheelEvent* event) override;     // Scrolls the page, never the value.
private:
    void MoveTo(double x);
};

// A check box with text that wraps.
class CheckRow : public QAbstractButton {
public:
    CheckRow(const QString& text, const QString& note, QWidget* parent);
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override;
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return {TheLook().Px(120), TheLook().Px(20)}; }
    void SetNote(const QString& note) { m_note = note; updateGeometry(); update(); }
protected:
    void paintEvent(QPaintEvent*) override;
private:
    QString m_note;
};

// A button with a small triangle: before the text on a section, after it on the game picker.
class ArrowButton : public QPushButton {
public:
    ArrowButton(bool section, QWidget* parent);
    void SetOpen(bool open) { m_open = open; update(); }
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return {TheLook().Px(60), sizeHint().height()}; }
protected:
    void paintEvent(QPaintEvent*) override;
private:
    bool m_section, m_open = false;
};

// Frame times as a line, with the cap as a dashed one.
class Graph : public QWidget {
public:
    explicit Graph(QWidget* parent) : QWidget(parent) {}
    void Set(std::vector<float> frameMs, double targetMs);
    QSize sizeHint() const override { return {TheLook().Px(200), TheLook().Px(100)}; }
    QSize minimumSizeHint() const override { return {TheLook().Px(80), TheLook().Px(100)}; }
protected:
    void paintEvent(QPaintEvent*) override;
private:
    std::vector<float> m_frames;
    double m_target = 0;
};

} // namespace flatline::linux_app
