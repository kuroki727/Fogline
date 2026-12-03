#include "storage/storage.hpp"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <expected>
#include <string_view>
#ifdef FOGLINE_LIBSECRET
#pragma push_macro("signals")
#undef signals
#include <libsecret/secret.h>
#pragma pop_macro("signals")
#endif
#include <sys/stat.h>
#include <unistd.h>

namespace fogline {
namespace {
QString path(QStandardPaths::StandardLocation location, const QString &name)
{
    return QStandardPaths::writableLocation(location) + '/' + name;
}

#ifdef FOGLINE_LIBSECRET
const SecretSchema profileSchema{"io.github.fogline.Profiles", SECRET_SCHEMA_NONE, {
    {"location", SECRET_SCHEMA_ATTRIBUTE_STRING}, {nullptr, SECRET_SCHEMA_ATTRIBUTE_STRING}
}, 0, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};

bool keyringAvailable()
{
    auto *service = secret_service_get_sync(SECRET_SERVICE_NONE, nullptr, nullptr);
    if (!service)
        return false;
    g_object_unref(service);
    return true;
}

std::expected<QByteArray, QString> readKeyring(const QByteArray &location)
{
    GError *error = nullptr;
    auto *secret = secret_password_lookup_sync(&profileSchema, nullptr, &error,
                                                "location", location.constData(), nullptr);
    if (error) {
        g_error_free(error);
        return std::unexpected(QStringLiteral("Could not read profiles from Secret Service."));
    }
    const QByteArray data(secret);
    secret_password_free(secret);
    return data;
}

bool writeKeyring(const QByteArray &location, const QByteArray &data)
{
    return secret_password_store_sync(&profileSchema, SECRET_COLLECTION_DEFAULT, "Fogline profiles",
                                      data.constData(), nullptr, nullptr, "location", location.constData(), nullptr);
}
#endif

constexpr auto owner = QFileDevice::ReadOwner | QFileDevice::WriteOwner;

std::expected<QByteArray, QString> readPrivate(const QString &path)
{
    struct stat status {};
    const auto native = QFile::encodeName(path);
    if (::lstat(native.constData(), &status) != 0 && errno == ENOENT)
        return QByteArray{};
    if (!S_ISREG(status.st_mode) || status.st_uid != ::geteuid() || (status.st_mode & 0077) != 0
        || status.st_size == 0 || status.st_size > 8 * 1024 * 1024)
        return std::unexpected(QStringLiteral("Storage file must be a nonempty private regular file owned by you."));
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return std::unexpected(QStringLiteral("Could not read the storage file."));
    return file.readAll();
}

QString writePrivate(const QString &path, const QByteArray &data)
{
    const auto parent = QFileInfo(path).absolutePath();
    if (!QDir().mkpath(parent))
        return QStringLiteral("Could not create the storage directory.");
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly) || !file.setPermissions(owner)
        || file.write(data) != data.size() || !file.commit())
        return QStringLiteral("Could not save data atomically.");
    return {};
}

// A flat TOML schema using basic strings, integers and booleans. JSON string
// escaping is a compatible subset of TOML basic string syntax.
QByteArray quote(const QString &value)
{
    const auto json = QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact);
    return json.mid(1, json.size() - 2);
}

bool readSettings(const QByteArray &data, Settings &settings)
{
    QMap<QByteArray, QByteArray> values;
    for (auto line : data.split('\n')) {
        line = line.trimmed();
        if (line.isEmpty() || line.startsWith('#'))
            continue;
        const auto separator = std::string_view(line.constData(), size_t(line.size())).find('=');
        if (separator == std::string_view::npos || separator == 0)
            return false;
        const auto key = line.left(qsizetype(separator)).trimmed();
        if (values.contains(key))
            return false;
        values.insert(key, line.mid(qsizetype(separator + 1)).trimmed());
    }
    if (values.take("version") != "1")
        return false;
    const auto string = [&values](const QByteArray &key, QString &target) {
        if (!values.contains(key))
            return true;
        const auto doc = QJsonDocument::fromJson("[" + values.take(key) + "]");
        if (!doc.isArray() || doc.array().size() != 1 || !doc.array().first().isString())
            return false;
        target = doc.array().first().toString();
        return true;
    };
    if (values.contains("port")) {
        bool ok = false;
        settings.port = values.take("port").toInt(&ok);
        if (!ok || settings.port < 1024 || settings.port > 65535)
            return false;
    }
    if (values.contains("animations")) {
        const auto value = values.take("animations");
        if (value != "true" && value != "false")
            return false;
        settings.animations = value == "true";
    }
    return string("binary", settings.binary) && string("bind", settings.bind)
        && string("xray_binary", settings.xrayBinary) && string("core", settings.coreChoice)
        && QStringList{"auto", "sing-box", "xray"}.contains(settings.coreChoice)
        && string("probe", settings.probe) && string("theme", settings.theme) && values.isEmpty();
}
}

QString runtimeDirectory()
{
    const auto base = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (base.isEmpty())
        return {};
    const auto directory = base + QStringLiteral("/fogline");
    const auto encoded = QFile::encodeName(directory);
    if (::mkdir(encoded.constData(), 0700) != 0 && errno != EEXIST)
        return {};
    struct stat status {};
    if (::lstat(encoded.constData(), &status) != 0 || !S_ISDIR(status.st_mode)
        || status.st_uid != ::geteuid() || (status.st_mode & 0077) != 0)
        return {};
    return directory;
}

Store loadStore()
{
    Store store;
    const auto settings = readPrivate(path(QStandardPaths::AppConfigLocation, "settings.toml"));
    if (!settings || (!settings->isEmpty() && !readSettings(*settings, store.settings))) {
        store.error = settings ? QStringLiteral("Invalid or unsupported settings.toml schema.") : settings.error();
        return store;
    }
    const auto location = path(QStandardPaths::AppDataLocation, "profiles.json");
    auto profiles = readPrivate(location);
    if (!profiles) {
        store.error = profiles.error();
        return store;
    }
    const bool keyringMarker = *profiles == "secret-service-v1\n";
    if (keyringMarker || profiles->isEmpty()) {
#ifdef FOGLINE_LIBSECRET
        store.keyring = keyringMarker || keyringAvailable();
        if (store.keyring)
            profiles = readKeyring(location.toUtf8());
#else
        if (keyringMarker)
            profiles = std::unexpected(QStringLiteral("This build needs libsecret to open the existing profile store."));
#endif
    }
    if (!profiles) {
        store.error = profiles.error();
        return store;
    }
    if (profiles->isEmpty())
        return store;
    const auto object = QJsonDocument::fromJson(*profiles).object();
    if (object.value("version").toInt() != 1 || !object.value("profiles").isArray()) {
        store.error = QStringLiteral("Invalid or unsupported profiles.json schema.");
        return store;
    }
    store.profiles = object.value("profiles").toArray();
    store.selected = object.value("selected").toString();
    store.subscriptions = object.value("subscriptions").toArray();
    return store;
}

QString saveProfiles(const QJsonArray &profiles, const QString &selected, const QJsonArray &subscriptions, bool keyring)
{
    using namespace Qt::StringLiterals;
    const auto data = QJsonDocument(QJsonObject{{"version", 1}, {"selected", selected},
                                               {"profiles", profiles}, {"subscriptions", subscriptions}}).toJson();
    const auto location = path(QStandardPaths::AppDataLocation, "profiles.json");
    if (data.size() > 8 * 1024 * 1024)
        return u"The profile store exceeds its size limit."_s;
    if (!keyring)
        return writePrivate(location, data);
#ifdef FOGLINE_LIBSECRET
    const auto error = writePrivate(location, "secret-service-v1\n");
    if (!error.isEmpty())
        return error;
    if (writeKeyring(location.toUtf8(), data))
        return {};
#endif
    return u"Could not save profiles to Secret Service."_s;
}

QString saveSettings(const Settings &settings)
{
    const auto data = "version = 1\nbinary = " + quote(settings.binary) + "\nbind = " + quote(settings.bind)
        + "\nxray_binary = " + quote(settings.xrayBinary) + "\ncore = " + quote(settings.coreChoice)
        + "\nport = " + QByteArray::number(settings.port) + "\nprobe = " + quote(settings.probe)
        + "\ntheme = " + quote(settings.theme) + "\nanimations = " + (settings.animations ? "true\n" : "false\n");
    return writePrivate(path(QStandardPaths::AppConfigLocation, "settings.toml"), data);
}
}
