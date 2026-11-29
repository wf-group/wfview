#include "LanguageController.h"

#include "logcategories.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QLocale>
#include <QQmlEngine>
#include <QSettings>
#include <QStandardPaths>
#include <QVariantMap>

#include <algorithm>
#include <memory>

namespace
{
const QString kTranslationDir = QStringLiteral(":/translations");
const QString kFilePrefix = QStringLiteral("wfview_");

// "wfview_zh_TW.qm" -> "zh_TW"
QString codeFromFileName(const QString& fileName)
{
    const QString base = QFileInfo(fileName).completeBaseName();
    return base.startsWith(kFilePrefix) ? base.mid(kFilePrefix.size()) : QString();
}
} // namespace

LanguageController::LanguageController(QObject* parent)
    : QObject(parent)
{
    scanTranslations();
}

LanguageController::~LanguageController()
{
    if (m_installed)
        QCoreApplication::removeTranslator(&m_translator);
}

QString LanguageController::savedLanguage(const QString& settingsFile)
{
    // Same file selection as SettingsController.
    std::unique_ptr<QSettings> settings;
    if (settingsFile.isNull())
    {
        settings = std::make_unique<QSettings>();
    }
    else
    {
        QString path;
        QString file = settingsFile;
        const QFileInfo info(settingsFile);
        if (!info.isAbsolute())
        {
            path = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
            if (path.isEmpty())
                path = QDir::homePath();
            path += "/";
            file = info.fileName();
        }
        settings = std::make_unique<QSettings>(path + file, QSettings::IniFormat);
#if (QT_VERSION < QT_VERSION_CHECK(6, 0, 0))
        settings->setIniCodec("UTF-8");
#endif
    }
    return settings->value(QStringLiteral("Interface/Language"), autoCode()).toString().trimmed();
}

bool LanguageController::apply(const QString& code)
{
    const QString normalized = code.trimmed().isEmpty() ? autoCode() : code.trimmed();
    if (m_applied && normalized.compare(m_currentCode, Qt::CaseInsensitive) == 0)
        return m_installed;
    m_applied = true;
    m_currentCode = normalized;

    if (m_installed)
    {
        QCoreApplication::removeTranslator(&m_translator);
        m_installed = false;
    }

    if (loadTranslation(m_translator, normalized))
        m_installed = QCoreApplication::installTranslator(&m_translator);

    qInfo(logSystem()) << "UI language" << normalized << "->"
                       << (m_installed ? m_translator.language() : QStringLiteral("untranslated"));

    if (m_engine)
        m_engine->retranslate();
    return m_installed;
}

bool LanguageController::loadTranslation(QTranslator& translator, const QString& code) const
{
    if (code.isEmpty() || code.compare(autoCode(), Qt::CaseInsensitive) == 0)
        return translator.load(QLocale(), QStringLiteral("wfview"), QStringLiteral("_"), kTranslationDir);

    if (code.compare(noneCode(), Qt::CaseInsensitive) == 0)
        return false;

    // Exact file first ("wfview_zh_HK", falling back to "wfview_zh"), then let
    // QLocale handle forms like "de-DE".
    return translator.load(kFilePrefix + code, kTranslationDir)
           || translator.load(QLocale(code), QStringLiteral("wfview"), QStringLiteral("_"), kTranslationDir);
}

QString LanguageController::displayName(const QString& code)
{
    const QLocale locale(code);
    QString name = locale.nativeLanguageName();
    if (name.isEmpty())
        return code;
    name[0] = name.at(0).toUpper();

    if (code.contains(QLatin1Char('_')))
    {
#if (QT_VERSION >= QT_VERSION_CHECK(6, 2, 0))
        const QString territory = locale.nativeTerritoryName();
#else
        const QString territory = locale.nativeCountryName();
#endif
        if (!territory.isEmpty())
            name += QStringLiteral(" (%1)").arg(territory);
    }
    return name;
}

void LanguageController::scanTranslations()
{
    const QStringList files = QDir(kTranslationDir).entryList({QStringLiteral("wfview_*.qm")}, QDir::Files);
    QList<QVariantMap> languages;
    for (const QString& file : files)
    {
        const QString code = codeFromFileName(file);
        QTranslator probe;
        if (code.isEmpty() || !probe.load(file, kTranslationDir) || probe.isEmpty())
            continue;
        languages.append({{QStringLiteral("code"), code}, {QStringLiteral("name"), displayName(code)}});
    }
    std::sort(languages.begin(), languages.end(), [](const QVariantMap& a, const QVariantMap& b) {
        return QString::localeAwareCompare(a.value("name").toString(), b.value("name").toString()) < 0;
    });
    for (const QVariantMap& entry : languages)
        m_available.append(entry);

    QTranslator detected;
    if (!loadTranslation(detected, autoCode()))
    {
        m_detectedName = QStringLiteral("English");
        return;
    }
#if (QT_VERSION >= QT_VERSION_CHECK(5, 15, 0))
    m_detectedCode = codeFromFileName(detected.filePath());
#endif
    m_detectedName = displayName(m_detectedCode.isEmpty() ? detected.language() : m_detectedCode);
}
