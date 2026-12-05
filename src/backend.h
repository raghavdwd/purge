#pragma once

#include <QAbstractItemModel>
#include <QProcess>
#include <QSet>
#include <QSortFilterProxyModel>
#include <QVariantMap>
#include <QStringList>
#include <QVector>

#include <memory>

class QEventLoopLocker;

// One installed application, with the package or Flatpak that owns its launcher.
struct Application {
    QString name;
    QString icon;
    QString desktopFile;
    QString package;
    QString installation;
    bool flatpak = false;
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
        InstallationRole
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
    explicit Backend(const QString &desktopDirectories = {}, const QString &pacman = {},
                     const QString &flatpak = {}, const QString &pkexec = {}, QObject *parent = nullptr);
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

signals:
    void queryChanged();
    void statusChanged();
    void errorChanged();
    void busyChanged();
    void revisionChanged();

public:
    struct Candidate {
        QString name;
        QString icon;
        QString path;
        QString flatpakId;
    };

private:
    void scanFinished();
    void setStatus(const QString &status);
    void setError(const QString &error);
    void setBusy(bool busy);
    static QStringList desktopDirectories();
    static QString tool(const QString &name, const QString &override);
    static QVector<Candidate> readCandidates(const QStringList &directories);

    QString m_pacman;
    QString m_flatpak;
    QString m_pkexec;
    QStringList m_directories;
    ApplicationModel m_model;
    QSortFilterProxyModel m_filtered;
    QProcess m_explicit;
    QProcess m_owned;
    QProcess m_flatpaks;
    QProcess m_remove;
    std::unique_ptr<QEventLoopLocker> m_locker;
    QVector<Candidate> m_candidates;
    QString m_explicitText;
    QString m_ownedText;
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
    bool m_flatpaksDone = false;
    bool m_busy = false;
    bool m_removing = false;
};
