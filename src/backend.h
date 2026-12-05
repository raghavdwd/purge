#pragma once

#include <QAbstractItemModel>
#include <QHash>
#include <QProcess>
#include <QSortFilterProxyModel>
#include <QStringList>
#include <QVariantMap>
#include <QVector>

#include <memory>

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
    QString package;
    QString installation;
    bool flatpak = false;
    bool appImage = false;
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

// Finds the graphical applications on the machine and removes the one picked
// in the window. Commands are injectable so tests use fakes, never the real
// package manager.
class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(QAbstractItemModel *apps READ apps CONSTANT)
    Q_PROPERTY(QString query READ query WRITE setQuery NOTIFY queryChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(int revision READ revision NOTIFY revisionChanged)

public:
    // A launcher found on disk, before anything is known about its owner.
    struct Candidate {
        QString name;
        QString iconName;
        QString comment;
        QString path;
        QString flatpakId;
        QString appImagePath;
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

    explicit Backend(const QString &desktopDirectories = {}, const QString &pacman = {},
                     const QString &flatpak = {}, const QString &pkexec = {},
                     const QString &iconDirectories = {}, const QString &appImageDirectories = {},
                     QObject *parent = nullptr);
    ~Backend() override;

    QAbstractItemModel *apps() { return &m_filtered; }
    QString query() const { return m_query; }
    void setQuery(const QString &query);
    QString status() const { return m_status; }
    QString error() const { return m_error; }
    bool busy() const { return m_busy; }
    int revision() const { return m_revision; }

    Q_INVOKABLE void refresh();
    Q_INVOKABLE void remove(int row);
    Q_INVOKABLE QVariantMap details(int row) const;

    static QHash<QString, Info> parsePacmanInfo(const QString &text);

signals:
    void queryChanged();
    void statusChanged();
    void errorChanged();
    void busyChanged();
    void revisionChanged();

private:
    void scanFinished();
    void removeAppImage(const Application &app);
    void countFinished(QProcess *process, QString *target, bool *done, int generation);
    void setStatus(const QString &status);
    void setError(const QString &error);
    void setBusy(bool busy);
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
    QStringList m_directories;
    QStringList m_icons;
    QStringList m_appImageDirectories;
    ApplicationModel m_model;
    QSortFilterProxyModel m_filtered;
    QProcess m_explicit;
    QProcess m_owned;
    QProcess m_info;
    QProcess m_flatpaks;
    QProcess m_remove;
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
    QString m_announce;
    int m_pending = 0;
    int m_generation = 0;
    int m_revision = 0;
    bool m_explicitDone = false;
    bool m_ownedDone = false;
    bool m_infoDone = false;
    bool m_flatpaksDone = false;
    bool m_busy = false;
    bool m_removing = false;
};
