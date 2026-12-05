#pragma once

#include <QAbstractItemModel>
#include <QHash>
#include <QProcess>
#include <QSortFilterProxyModel>
#include <QStringList>
#include <QTimer>
#include <QVariantMap>
#include <QVector>

#include <memory>

#include "filepicker.h"

class QEventLoopLocker;

// One installed application, with the package or Flatpak that owns its launcher
// and what pacman or Flatpak report about it.
struct Application {
    QString name;
    QString iconPath;
    QString desktopFile;
    QString description;
    QString version;
    QString size;
    QString requiredBy;
    QString installed;
    QString appImagePath;
    QString archivePath;
    QString package;
    QString installation;
    bool flatpak = false;
    bool appImage = false;
    bool archive = false;
};

// The list QML sees. A value the window displays is a role with a notify, not
// an invokable getter, so the view updates when the scan finishes.
class ApplicationModel : public QAbstractListModel {
    Q_OBJECT

public:
    enum Role {
        NameRole = Qt::UserRole + 1,
        IconRole,
        PackageRole,
        SourceRole,
        InstallationRole,
        DescriptionRole,
        VersionRole,
        SizeRole,
        RequiredByRole,
        InstalledRole,
        IconUrlRole
    };
    Q_ENUM(Role)

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    void setApplications(const QVector<Application> &applications);
    Application applicationAt(int row) const;

private:
    QVector<Application> m_applications;
};

// Finds the graphical applications on the machine, removes the one picked
// in the window, and installs the file the user picks or drops. Commands
// are injectable so tests use fakes, never the real package manager.
class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(QAbstractItemModel *apps READ apps CONSTANT)
    Q_PROPERTY(QString query READ query WRITE setQuery NOTIFY queryChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(int revision READ revision NOTIFY revisionChanged)
    Q_PROPERTY(QVariantMap pendingInstall READ pendingInstall NOTIFY pendingInstallChanged)
    Q_PROPERTY(bool installPending READ installPending NOTIFY pendingInstallChanged)
    Q_PROPERTY(bool installing READ installing NOTIFY installingChanged)
    Q_PROPERTY(bool installFailed READ installFailed NOTIFY installingChanged)
    Q_PROPERTY(double installProgress READ installProgress NOTIFY installProgressChanged)
    Q_PROPERTY(QString installLog READ installLog NOTIFY installLogChanged)
    Q_PROPERTY(QString installName READ installName NOTIFY installingChanged)

public:
    // A launcher found on disk, before anything is known about its owner.
    struct Candidate {
        QString name;
        QString iconName;
        QString comment;
        QString path;
        QString flatpakId;
        QString appImagePath;
        QString executablePath;
        bool loose = false;
    };

    // What pacman reports about one package.
    struct Info {
        QString version;
        QString description;
        QString size;
        QString requiredBy;
        QString installed;
    };

    // A file examined and ready for the confirm sheet, before anything is
    // copied or unpacked. Type: 0 AppImage, 1 Flatpak bundle, 2 archive.
    struct PendingInstall {
        QString path;
        int type = -1;
        QString name;
        QString slug;
        QString size;
        QString destination;
        bool replace = false;
        qint64 sizeBytes = 0;
        qint64 totalBytes = 0;
    };

    explicit Backend(const QString &desktopDirectories = {}, const QString &pacman = {},
                     const QString &flatpak = {}, const QString &pkexec = {},
                     const QString &iconDirectories = {}, const QString &appImageDirectories = {},
                     FilePicker *picker = nullptr, const QString &tar = {}, const QString &unzip = {},
                     const QString &cp = {}, const QString &archiveDirectory = {},
                     const QString &flatpakExportsDirectory = {}, QObject *parent = nullptr);
    ~Backend() override;

    QAbstractItemModel *apps() { return &m_filtered; }
    QString query() const { return m_query; }
    void setQuery(const QString &query);
    QString status() const { return m_status; }
    QString error() const { return m_error; }
    bool busy() const { return m_busy; }
    int revision() const { return m_revision; }
    QVariantMap pendingInstall() const;
    bool installPending() const { return m_hasPending; }
    bool installing() const { return m_installing.type >= 0; }
    bool installFailed() const { return m_installFailed; }
    double installProgress() const { return m_installProgress; }
    QString installLog() const { return m_installLog; }
    QString installName() const { return m_installName; }

    Q_INVOKABLE void refresh();
    Q_INVOKABLE void remove(int row);
    Q_INVOKABLE QVariantMap details(int row) const;
    Q_INVOKABLE void pickInstallFile();
    Q_INVOKABLE void prepareInstall(const QString &path);
    Q_INVOKABLE void cancelInstall();
    Q_INVOKABLE void dismissInstallResult();
    Q_INVOKABLE void install();

    static QHash<QString, Info> parsePacmanInfo(const QString &text);
    static QString slugify(const QString &name);

signals:
    void queryChanged();
    void statusChanged();
    void errorChanged();
    void busyChanged();
    void revisionChanged();
    void pendingInstallChanged();
    void installingChanged();
    void installProgressChanged();
    void installLogChanged();

private:
    void scanFinished();
    void countFinished(QProcess *process, QString *target, bool *done, int generation);
    void removeAppImage(const Application &app);
    QString userApplicationsDirectory() const;
    void linkFlatpakLauncher(const Application &app);
    void removeArchive(const Application &app);
    void setStatus(const QString &status);
    void setError(const QString &error);
    void setBusy(bool busy);
    void setPending(const PendingInstall &pending);
    void clearPending();
    void finishInstall(bool success, const QString &detail, bool withLauncher = true);
    void onInstallProcessFinished(int code, QProcess::ExitStatus exit);
    void appendInstallLog(const QString &text);
    void setInstallProgress(double progress);
    void updateInstallProgress();
    void onListFinished(int code, QProcess::ExitStatus exit);
    bool writeLauncher(const QString &slug, const QString &name, const QString &executable,
                       const QString &icon, const QString &comment);
    bool buildArchiveLauncher(const QString &destination);
    static QStringList desktopDirectories();
    static QStringList iconDirectories();
    static QStringList defaultAppImageDirectories();
    static QString tool(const QString &name, const QString &override);
    static QString resolveIcon(const QString &name, const QStringList &directories);
    static QVector<Candidate> readCandidates(const QStringList &directories,
                                             const QStringList &appImageDirectories);

    QString m_pacman;
    QString m_flatpak;
    QString m_pkexec;
    QString m_tar;
    QString m_unzip;
    QString m_cp;
    QStringList m_directories;
    QStringList m_icons;
    QStringList m_appImageDirectories;
    QString m_appsDirectory;
    QString m_archiveRoot;
    QString m_flatpakExports;
    FilePicker *m_picker = nullptr;
    ApplicationModel m_model;
    QSortFilterProxyModel m_filtered;
    QProcess m_explicit;
    QProcess m_owned;
    QProcess m_info;
    QProcess m_flatpaks;
    QProcess m_remove;
    QProcess m_list;
    QProcess m_install;
    QTimer m_progressTimer;
    std::unique_ptr<QEventLoopLocker> m_locker;
    QVector<Candidate> m_candidates;
    QString m_explicitText;
    QString m_ownedText;
    QString m_infoText;
    QString m_flatpakText;
    QString m_query;
    QString m_status;
    QString m_error;
    QString m_removingName;
    QString m_removingPackage;
    QString m_announce;
    QString m_installLog;
    QString m_installName;
    double m_installProgress = -1;
    bool m_installFailed = false;
    bool m_installCancelled = false;
    PendingInstall m_pending;
    PendingInstall m_preparing;
    PendingInstall m_installing;
    bool m_hasPending = false;
    QStringList m_listEntries;
    int m_listStage = 0;
    int m_scanPending = 0;
    int m_generation = 0;
    int m_revision = 0;
    bool m_explicitDone = false;
    bool m_ownedDone = false;
    bool m_infoDone = false;
    bool m_flatpaksDone = false;
    bool m_busy = false;
    bool m_removing = false;
};
