#pragma once

#include <QCache>
#include <QFontMetrics>
#include <QLabel>
#include <QPainterPath>
#include <QStyleOptionToolButton>
#include <QStylePainter>
#include <QTextLayout>
#include <QToolButton>
#include <QtMath>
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
    QFont font(QStringLiteral("Inter"));
    font.setPixelSize(qMax(13, pixels));
    font.setWeight(pixels <= 11 && weight == QFont::Normal ? QFont::DemiBold : weight);
    setCrispFontRendering(font);
    return font;
}

inline void drawCrispText(QPainter &painter, const QRectF &area, Qt::Alignment alignment,
                          const QString &text, const QColor &ink)
{
    if (text.isEmpty())
        return;
    struct GlyphRun {
        QPainterPath path;
        qreal width;
        qreal baseline;
    };
    // Reuse shaped outlines when scrolling repaints the same text at another position.
    using CacheKey = std::pair<QFont, QString>;
    static QCache<CacheKey, GlyphRun> runs(1024 * 1024);
    const CacheKey key(painter.font(), text);
    const auto *run = runs.object(key);
    GlyphRun uncached;
    if (!run) {
        const auto &font = key.first;
        const QFontMetricsF metrics(font);
        uncached = {{}, metrics.horizontalAdvance(text), (metrics.ascent() - metrics.descent()) / 2};
        // Inter variable glyphs can contain overlapping contours.
        uncached.path.setFillRule(Qt::WindingFill);
        uncached.path.addText(QPointF(), font, text);
        const auto cost = 128 + uncached.path.elementCount() * qsizetype(sizeof(QPainterPath::Element));
        if (cost <= runs.maxCost()) {
            auto *cached = new GlyphRun(uncached);
            runs.insert(key, cached, cost);
            run = cached;
        } else {
            run = &uncached;
        }
    }
    const auto x = alignment.testFlag(Qt::AlignHCenter) ? area.center().x() - run->width / 2
                   : alignment.testFlag(Qt::AlignRight) ? area.right() - run->width : area.left();
    const auto origin = pixelAligned(painter, QPointF(x, area.center().y() + run->baseline));
    painter.save();
    // Effect painters can arrive with antialiasing disabled. These glyphs are
    // vector paths, so TextAntialiasing alone does not smooth their edges.
    painter.setRenderHint(QPainter::Antialiasing);
    painter.translate(origin);
    painter.fillPath(run->path, ink);
    painter.restore();
}

class CrispLabel : public QLabel {
public:
    CrispLabel(const QString &text, QColor ink) : QLabel(text), ink(std::move(ink)) {}

    void elideWhenNarrow() { elide = true; }

    void wrapToWidth()
    {
        breakLongWords = true;
        setWordWrap(true);
        auto policy = sizePolicy();
        policy.setHorizontalPolicy(QSizePolicy::Ignored);
        policy.setHeightForWidth(true);
        setSizePolicy(policy);
    }

    int heightForWidth(int width) const override
    {
        if (!breakLongWords)
            return QLabel::heightForWidth(width);
        QTextLayout layout(layoutText(), font());
        return qCeil(wrapLines(layout, width));
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setFont(font());
        const auto area = contentsRect();
        if (!wordWrap()) {
            if (elide && area.width() < fontMetrics().horizontalAdvance(QStringLiteral("…")))
                return;
            drawCrispText(p, area, alignment(), elide ? fontMetrics().elidedText(text(), Qt::ElideRight, area.width()) : text(), ink);
            return;
        }

        const auto content = layoutText();
        QTextLayout layout(content, font(), this);
        const qreal height = wrapLines(layout, area.width());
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
    QString layoutText() const
    {
        auto content = text();
        return content.replace(u'\n', QChar::LineSeparator);
    }

    qreal wrapLines(QTextLayout &layout, int width) const
    {
        QTextOption options;
        options.setWrapMode(breakLongWords ? QTextOption::WrapAtWordBoundaryOrAnywhere : QTextOption::WordWrap);
        layout.setTextOption(options);
        qreal height = 0;
        layout.beginLayout();
        for (auto line = layout.createLine(); line.isValid(); line = layout.createLine()) {
            line.setLineWidth(qMax(1, width));
            line.setLeadingIncluded(true);
            line.setPosition(QPointF(0, height));
            height += line.height();
        }
        layout.endLayout();
        return height;
    }

    QColor ink;
    bool breakLongWords = false;
    bool elide = false;
};

class CrispToolButton : public QToolButton {
public:
    explicit CrispToolButton(const QColor &ink) : ink(ink) {}

protected:
    void paintEvent(QPaintEvent *) override
    {
        QStyleOptionToolButton option;
        initStyleOption(&option);
        const bool iconBesideText = option.toolButtonStyle == Qt::ToolButtonTextBesideIcon && !option.icon.isNull();
        const auto glyph = option.icon;
        if (iconBesideText)
            option.icon = {};
        option.text.clear();
        QStylePainter painter(this);
        painter.drawComplexControl(QStyle::CC_ToolButton, option);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setFont(font());
        painter.setOpacity(isEnabled() ? 1.0 : 0.45);
        auto labelArea = rect().adjusted(8, 0, -8, 0);
        if (iconBesideText) {
            const auto side = iconSize().boundedTo(QSize(18, labelArea.height()));
            const QRect iconArea(QPoint(labelArea.left(), rect().center().y() - side.height() / 2), side);
            glyph.paint(&painter, iconArea);
            labelArea.setLeft(iconArea.right() + 9);
        }
        painter.setClipRect(labelArea);
        drawCrispText(painter, labelArea, iconBesideText ? Qt::AlignLeft : Qt::AlignCenter,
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
