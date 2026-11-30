#pragma once

#include <QFontMetrics>
#include <QLabel>
#include <QPainterPath>
#include <QStyleOptionToolButton>
#include <QStylePainter>
#include <QTextLayout>
#include <QToolButton>
#include <utility>

inline QPointF pixelAligned(const QPainter &painter, const QPointF &point)
{
    const auto transform = painter.deviceTransform();
    const auto device = transform.map(point);
    return transform.inverted().map(QPointF(qRound(device.x()), qRound(device.y())));
}

inline void setCrispFontRendering(QFont &font)
{
    font.setHintingPreference(QFont::PreferFullHinting);
    font.setStyleStrategy(static_cast<QFont::StyleStrategy>(QFont::PreferAntialias | QFont::NoSubpixelAntialias));
}

inline QFont uiFont(int pixels, QFont::Weight weight = QFont::Normal)
{
    QFont font(QStringLiteral("Nunito"));
    font.setPixelSize(qMax(13, pixels));
    font.setWeight(pixels <= 11 && weight == QFont::Normal ? QFont::DemiBold : weight);
    setCrispFontRendering(font);
    return font;
}

inline void drawCrispText(QPainter &painter, const QRectF &area, Qt::Alignment alignment,
                          const QString &text, const QColor &ink)
{
    const QFontMetricsF metrics(painter.font());
    const auto width = metrics.horizontalAdvance(text);
    const auto x = alignment.testFlag(Qt::AlignHCenter) ? area.center().x() - width / 2
                   : alignment.testFlag(Qt::AlignRight) ? area.right() - width : area.left();
    const qreal y = area.center().y() + (metrics.ascent() - metrics.descent()) / 2;
    QPainterPath glyphs;
    glyphs.addText(pixelAligned(painter, QPointF(x, y)), painter.font(), text);
    painter.fillPath(glyphs, ink);
}

class CrispLabel : public QLabel {
public:
    CrispLabel(const QString &text, QColor ink) : QLabel(text), ink(std::move(ink)) {}

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setFont(font());
        const auto area = contentsRect();
        if (!wordWrap()) {
            drawCrispText(p, area, alignment(), text(), ink);
            return;
        }

        auto content = text();
        content.replace(u'\n', QChar::LineSeparator);
        QTextLayout layout(content, font(), this);
        QTextOption options;
        options.setWrapMode(QTextOption::WordWrap);
        layout.setTextOption(options);
        qreal height = 0;
        layout.beginLayout();
        for (auto line = layout.createLine(); line.isValid(); line = layout.createLine()) {
            line.setLineWidth(area.width());
            line.setLeadingIncluded(true);
            line.setPosition(QPointF(0, height));
            height += line.height();
        }
        layout.endLayout();

        const auto align = alignment();
        const qreal available = qMax(0.0, area.height() - height);
        const qreal top = area.top() + (align.testFlag(Qt::AlignVCenter) ? available / 2
                                     : align.testFlag(Qt::AlignBottom) ? available : 0);
        for (int i = 0; i < layout.lineCount(); ++i) {
            const auto line = layout.lineAt(i);
            const auto value = content.mid(line.textStart(), line.textLength()).trimmed();
            drawCrispText(p, QRectF(area.x(), top + line.y(), area.width(), line.height()), align, value, ink);
        }
    }
private:
    QColor ink;
};

class CrispToolButton : public QToolButton {
public:
    explicit CrispToolButton(const QColor &ink) : ink(ink) {}

protected:
    void paintEvent(QPaintEvent *) override
    {
        QStyleOptionToolButton option;
        initStyleOption(&option);
        option.text.clear();
        QStylePainter painter(this);
        painter.drawComplexControl(QStyle::CC_ToolButton, option);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setFont(font());
        painter.setOpacity(isEnabled() ? 1.0 : 0.45);
        const auto labelArea = rect().adjusted(8, 0, -8, 0);
        painter.setClipRect(labelArea);
        drawCrispText(painter, labelArea, Qt::AlignCenter,
                      fontMetrics().elidedText(text(), Qt::ElideRight, labelArea.width()), ink);
    }

private:
    QColor ink;
};

inline QLabel *textLabel(const QString &value, int pixels, const QColor &ink, QFont::Weight weight = QFont::Normal)
{
    auto *label = new CrispLabel(value, ink);
    label->setTextFormat(Qt::PlainText);
    label->setFont(uiFont(pixels, weight));
    return label;
}
