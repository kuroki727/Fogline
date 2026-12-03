#pragma once

#include <QColor>
#include <QMap>
#include <QObject>
#include <QVariantAnimation>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>
#include <optional>

namespace fogline {
using Palette = QMap<QString, QColor>;

class PaletteProvider {
public:
    virtual ~PaletteProvider() = default;
    virtual QStringList names() const = 0;
    virtual std::optional<Palette> load(const QString &name) const = 0;
};

class BuiltinPaletteProvider final : public PaletteProvider {
public:
    BuiltinPaletteProvider();
    QStringList names() const override;
    std::optional<Palette> load(const QString &name) const override;
private:
    QMap<QString, Palette> palettes_;
};

class ThemeManager : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Managed by Fogline")
    Q_PROPERTY(QVariantMap palette READ palette NOTIFY paletteChanged FINAL)
    Q_PROPERTY(QStringList names READ names CONSTANT FINAL)
    Q_PROPERTY(QString font READ font CONSTANT FINAL)
public:
    explicit ThemeManager(QObject *parent = nullptr);
    QVariantMap palette() const;
    QStringList names() const { return provider_.names(); }
    QString font() const { return font_; }
    bool apply(const QString &name, bool animate);

signals:
    void paletteChanged();

private:
    BuiltinPaletteProvider provider_;
    Palette current_;
    Palette from_;
    Palette to_;
    QVariantAnimation animation_;
    QString font_;
};
}
