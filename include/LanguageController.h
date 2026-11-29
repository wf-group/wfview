#pragma once

#include <QObject>
#include <QString>
#include <QTranslator>
#include <QVariantList>

class QQmlEngine;

// Owns the wfview UI translator and lets QML switch the UI language while
// wfview runs. QML text (qsTr) updates immediately; text built in C++ updates
// on the next launch.
//
// Language codes, as stored in Interface/Language:
//   "auto" or ""  follow the system locale
//   "none"        no translation (the untranslated English source text)
//   other         a translation file code, for example "de" or "zh_TW"
class LanguageController : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString autoCode READ autoCode CONSTANT)
    Q_PROPERTY(QString noneCode READ noneCode CONSTANT)
    Q_PROPERTY(QString detectedLanguageName READ detectedLanguageName CONSTANT)
    Q_PROPERTY(QString detectedCode READ detectedCode CONSTANT)
    Q_PROPERTY(QVariantList availableLanguages READ availableLanguages CONSTANT)

public:
    explicit LanguageController(QObject* parent = nullptr);
    ~LanguageController() override;

    static QString autoCode() { return QStringLiteral("auto"); }
    static QString noneCode() { return QStringLiteral("none"); }

    // Read Interface/Language from the settings file wfview will use. An empty
    // settingsFile means the platform default QSettings location.
    static QString savedLanguage(const QString& settingsFile);

    void setEngine(QQmlEngine* engine) { m_engine = engine; }

    // Name of the translation "auto" loads on this machine.
    QString detectedLanguageName() const { return m_detectedName; }

    // Translation file code "auto" loads ("de", "zh_TW"), or empty if none.
    QString detectedCode() const { return m_detectedCode; }

    // [{ code, name }] for each translation built into wfview, sorted by name.
    QVariantList availableLanguages() const { return m_available; }

    // Install the translation for code (see the class comment) and retranslate
    // any loaded QML. A repeat of the current code does nothing. Returns true
    // if a translation is installed.
    Q_INVOKABLE bool apply(const QString& code);

private:
    bool loadTranslation(QTranslator& translator, const QString& code) const;
    static QString displayName(const QString& code);
    void scanTranslations();

    QTranslator m_translator;
    bool m_installed = false;
    bool m_applied = false;
    QString m_currentCode;
    QQmlEngine* m_engine = nullptr;
    QString m_detectedName;
    QString m_detectedCode;
    QVariantList m_available;
};
