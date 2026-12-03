#include "appearance/theme.hpp"

#include <QFile>
#include <QFontDatabase>
#include <QJsonDocument>
#include <QJsonObject>

namespace fogline {
BuiltinPaletteProvider::BuiltinPaletteProvider()
{
    QFile file(":/qt/qml/Fogline/resources/palettes/themes.json");
    if (!file.open(QIODevice::ReadOnly))
        qFatal("Fogline palette resource is missing");
    const auto themes = QJsonDocument::fromJson(file.readAll()).object();
    const QStringList tokens{"background", "surface", "surfaceAlt", "surfaceHover", "surfacePressed",
        "border", "borderFocused", "text", "textSecondary", "textMuted", "accent", "accentForeground",
        "success", "warning", "error", "selection", "graphDownload", "graphUpload"};
    for (auto item = themes.begin(); item != themes.end(); ++item) {
        const auto entries = item.value().toObject();
        Palette palette;
        for (const auto &token : tokens) {
            const QColor color(entries.value(token).toString());
            if (color.isValid() && color.alpha() == 255)
                palette.insert(token, color);
        }
        if (palette.size() == tokens.size())
            palettes_.insert(item.key(), palette);
    }
}

QStringList BuiltinPaletteProvider::names() const { return palettes_.keys(); }

std::optional<Palette> BuiltinPaletteProvider::load(const QString &name) const
{
    const auto palette = palettes_.constFind(name);
    if (palette == palettes_.cend())
        return std::nullopt;
    return *palette;
}

ThemeManager::ThemeManager(QObject *parent) : QObject(parent)
{
    font_ = QFontDatabase::hasFamily("Adwanta Mono") ? QStringLiteral("Adwanta Mono")
                                                   : QFontDatabase::systemFont(QFontDatabase::FixedFont).family();
    if (!apply(QStringLiteral("Roadside Night"), false))
        qFatal("Fogline default palette is invalid");
    animation_.setDuration(350);
    animation_.setStartValue(0.0);
    animation_.setEndValue(1.0);
    connect(&animation_, &QVariantAnimation::valueChanged, this, [this](const QVariant &value) {
        if (from_.isEmpty())
            return;
        const double ratio = value.toDouble();
        const auto mix = [ratio](float a, float b) { return a + (b - a) * ratio; };
        for (auto token = to_.cbegin(); token != to_.cend(); ++token) {
            const auto start = from_.value(token.key());
            const auto end = token.value();
            current_[token.key()] = QColor::fromRgbF(mix(start.redF(), end.redF()),
                mix(start.greenF(), end.greenF()), mix(start.blueF(), end.blueF()));
        }
        emit paletteChanged();
    });
}

bool ThemeManager::apply(const QString &name, bool animate)
{
    const auto palette = provider_.load(name);
    if (!palette)
        return false;
    animation_.stop();
    if (!animate || current_.isEmpty() || current_ == *palette) {
        current_ = *palette;
        emit paletteChanged();
        return true;
    }
    from_ = current_;
    to_ = *palette;
    animation_.start();
    return true;
}

QVariantMap ThemeManager::palette() const
{
    QVariantMap result;
    for (auto token = current_.cbegin(); token != current_.cend(); ++token)
        result.insert(token.key(), token.value());
    return result;
}
}
