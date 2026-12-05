#include "backend.h"

#include <QCollator>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>

#include <algorithm>

namespace {

// Desktop entries are INI-like, but only the untranslated, plain keys matter
// here: the localized Name[da] lines must not win over Name.
Backend::Candidate readDesktopFile(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};

    QString name, icon, exec, flatpakId;
    bool hidden = false;
    while (!file.atEnd()) {
        const QString line = QString::fromUtf8(file.readLine()).trimmed();
        if (line.isEmpty() || line.startsWith('#') || line.startsWith('['))
            continue;
        const qsizetype equals = line.indexOf('=');
        if (equals < 0)
            continue;
        const QString key = line.left(equals).trimmed();
        const QString value = line.mid(equals + 1).trimmed();
        if (key == "Name" && name.isEmpty())
            name = value;
        else if (key == "Icon" && icon.isEmpty())
            icon = value;
        else if (key == "Exec" && exec.isEmpty())
            exec = value;
        else if (key == "X-Flatpak" && flatpakId.isEmpty())
            flatpakId = value;
        else if ((key == "NoDisplay" || key == "Hidden") && value.compare("true", Qt::CaseInsensitive) == 0)
            hidden = true;
    }
    if (hidden || name.isEmpty() || exec.isEmpty())
        return {};

    Backend::Candidate candidate;
    candidate.name = name;
    candidate.icon = QDir::isAbsolutePath(icon) && QFileInfo::exists(icon) ? icon : QString();
    candidate.path = path;
    candidate.flatpakId = flatpakId;
    return candidate;
}

QString findTool(const QString &name) {
    const QString found = QStandardPaths::findExecutable(name);
    if (!found.isEmpty())
        return found;
    // pacman and flatpak live in /usr/sbin on some systems, outside PATH.
    for (const QString directory : {"/usr/bin/", "/usr/sbin/", "/bin/"})
        if (QFileInfo::exists(directory + name))
            return directory + name;
    return {};
}

} // namespace

int ApplicationModel::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : m_applications.size();
}

QVariant ApplicationModel::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.row() >= m_applications.size())
        return {};
    const Application &app = m_applications.at(index.row());
    switch (role) {
    case Qt::DisplayRole:
    case NameRole:
        return app.name;
    case IconRole:
        return app.icon;
    case PackageRole:
        return app.package;
    case SourceRole:
        return app.flatpak ? 1 : 0;
    case InstallationRole:
        return app.installation;
    default:
        return {};
    }
}

QHash<int, QByteArray> ApplicationModel::roleNames() const {
    return {{NameRole, "name"}, {IconRole, "icon"}, {PackageRole, "packageName"},
            {SourceRole, "source"}, {InstallationRole, "installation"}};
}

void ApplicationModel::setApplications(const QVector<Application> &applications) {
    beginResetModel();
    m_applications = applications;
    endResetModel();
}

Application ApplicationModel::applicationAt(int row) const {
    return row >= 0 && row < m_applications.size() ? m_applications.at(row) : Application{};
}

Backend::Backend(const QString &desktopDirectories, const QString &pacman, const QString &flatpak,
                 const QString &pkexec, QObject *parent)
    : QObject(parent),
      m_pacman(tool("pacman", pacman)),
      m_flatpak(tool("flatpak", flatpak)),
      m_pkexec(tool("pkexec", pkexec)),
      m_directories(desktopDirectories.isEmpty() ? Backend::desktopDirectories()
                                                  : desktopDirectories.split(':', Qt::SkipEmptyParts)) {
    m_filtered.setSourceModel(&m_model);
    m_filtered.setFilterRole(ApplicationModel::NameRole);
    m_filtered.setFilterCaseSensitivity(Qt::CaseInsensitive);

    connect(&m_remove, &QProcess::finished, this, [this](int code, QProcess::ExitStatus exit) {
        if (!m_removing)
            return;
        const QString name = m_removingName;
        const QString output = QString::fromUtf8(m_remove.readAllStandardOutput()).trimmed();
        const QString error = QString::fromUtf8(m_remove.readAllStandardError()).trimmed();
        m_removing = false;
        m_locker.reset();
        if (code == 0 && exit == QProcess::NormalExit) {
            m_announce = tr("Removed %1").arg(name);
            setError({});
            refresh();
        } else {
            setStatus(tr("Could not remove %1").arg(name));
            setError(error.isEmpty() ? output : error);
        }
    });
    // A command that cannot start still finishes the work and lets the window close.
    connect(&m_remove, &QProcess::errorOccurred, this, [this] {
        if (!m_removing)
            return;
        const QString name = m_removingName;
        m_removing = false;
        m_locker.reset();
        setStatus(tr("Could not remove %1").arg(name));
        setError(m_remove.errorString());
    });
    refresh();
}

Backend::~Backend() {
    disconnect(&m_explicit);
    disconnect(&m_owned);
    disconnect(&m_flatpaks);
    disconnect(&m_remove);
    for (QProcess *process : {&m_explicit, &m_owned, &m_flatpaks, &m_remove})
        if (process->state() != QProcess::NotRunning) {
            process->kill();
            process->waitForFinished(1000);
        }
}

void Backend::setQuery(const QString &query) {
    if (m_query == query)
        return;
    m_query = query;
    m_filtered.setFilterFixedString(query);
    ++m_revision;
    emit revisionChanged();
    emit queryChanged();
}

void Backend::setStatus(const QString &status) {
    if (m_status == status)
        return;
    m_status = status;
    emit statusChanged();
}

void Backend::setError(const QString &error) {
    if (m_error == error)
        return;
    m_error = error;
    emit errorChanged();
}

void Backend::setBusy(bool busy) {
    if (m_busy == busy)
        return;
    m_busy = busy;
    emit busyChanged();
}

QString Backend::tool(const QString &name, const QString &override) {
    return override.isEmpty() ? findTool(name) : override;
}

QStringList Backend::desktopDirectories() {
    QStringList directories = QStandardPaths::standardLocations(QStandardPaths::ApplicationsLocation);
    directories << QDir::homePath() + "/.local/share/applications";
    directories.removeDuplicates();
    return directories;
}

QVector<Backend::Candidate> Backend::readCandidates(const QStringList &directories) {
    QVector<Candidate> candidates;
    QSet<QString> seen;
    for (const QString &directory : directories) {
        const QFileInfoList files = QDir(directory).entryInfoList({"*.desktop"}, QDir::Files, QDir::Name);
        for (const QFileInfo &file : files) {
            if (seen.contains(file.fileName()))
                continue;
            seen.insert(file.fileName());
            const Candidate candidate = readDesktopFile(file.absoluteFilePath());
            if (!candidate.name.isEmpty())
                candidates << candidate;
        }
    }
    return candidates;
}

void Backend::refresh() {
    // A refresh during a scan replaces it; old replies are ignored by their
    // generation, but the processes have to be released first.
    for (QProcess *process : {&m_explicit, &m_owned, &m_flatpaks})
        if (process->state() != QProcess::NotRunning) {
            process->kill();
            process->waitForFinished(1000);
        }

    m_candidates = readCandidates(m_directories);
    m_explicitDone = m_ownedDone = m_flatpaksDone = false;
    m_explicitText.clear();
    m_ownedText.clear();
    m_flatpakText.clear();
    setError({});
    setBusy(true);
    setStatus(tr("Scanning applications…"));

    ++m_generation;
    const int generation = m_generation;
    constexpr auto once = Qt::SingleShotConnection;

    // Each of the three queries reports once, whichever comes first, and the
    // list is built when the last one is in. None of them blocks the GUI.
    auto collected = [this, generation](QProcess *process, QString *target, bool *done) {
        if (*done || generation != m_generation)
            return;
        *done = true;
        *target = QString::fromUtf8(process->readAllStandardOutput());
        if (--m_pending == 0)
            scanFinished();
    };

    if (m_pacman.isEmpty()) {
        setStatus(tr("Cannot find pacman"));
        setBusy(false);
        m_model.setApplications({});
        return;
    }

    m_pending = m_flatpak.isEmpty() ? 2 : 3;

    connect(&m_explicit, &QProcess::finished, this,
            [this, collected, generation] { collected(&m_explicit, &m_explicitText, &m_explicitDone); }, once);
    connect(&m_explicit, &QProcess::errorOccurred, this,
            [this, collected] { collected(&m_explicit, &m_explicitText, &m_explicitDone); }, once);
    m_explicit.start(m_pacman, {"-Qqe"});

    connect(&m_owned, &QProcess::finished, this,
            [this, collected] { collected(&m_owned, &m_ownedText, &m_ownedDone); }, once);
    connect(&m_owned, &QProcess::errorOccurred, this,
            [this, collected] { collected(&m_owned, &m_ownedText, &m_ownedDone); }, once);
    QStringList paths;
    for (const Candidate &candidate : m_candidates)
        paths << candidate.path;
    m_owned.start(m_pacman, QStringList{"-Qo"} << paths);

    if (!m_flatpak.isEmpty()) {
        connect(&m_flatpaks, &QProcess::finished, this,
                [this, collected] { collected(&m_flatpaks, &m_flatpakText, &m_flatpaksDone); }, once);
        connect(&m_flatpaks, &QProcess::errorOccurred, this,
                [this, collected] { collected(&m_flatpaks, &m_flatpakText, &m_flatpaksDone); }, once);
        m_flatpaks.start(m_flatpak, {"list", "--app", "--columns=application,installation"});
    }
}

void Backend::scanFinished() {
    const QStringList explicitPackages = m_explicitText.split('\n', Qt::SkipEmptyParts);
    QSet<QString> installed;
    for (const QString &line : explicitPackages)
        installed.insert(line.trimmed());

    QHash<QString, QString> ownedBy;
    static const QRegularExpression ownership(R"re(^(.+?) is owned by (\S+) \S+\s*$)re");
    for (const QString &line : m_ownedText.split('\n', Qt::SkipEmptyParts)) {
        const auto match = ownership.match(line.trimmed());
        if (match.hasMatch())
            ownedBy.insert(match.captured(1), match.captured(2));
    }

    QHash<QString, QString> flatpakInstall;
    for (const QString &line : m_flatpakText.split('\n', Qt::SkipEmptyParts)) {
        const QString id = line.section('\t', 0, 0).trimmed();
        const QString installation = line.section('\t', 1, 1).trimmed();
        if (!id.isEmpty())
            flatpakInstall.insert(id, installation);
    }

    QVector<Application> applications;
    for (const Candidate &candidate : m_candidates) {
        Application app;
        app.name = candidate.name;
        app.icon = candidate.icon;
        app.desktopFile = candidate.path;
        if (!candidate.flatpakId.isEmpty() && flatpakInstall.contains(candidate.flatpakId)) {
            app.flatpak = true;
            app.package = candidate.flatpakId;
            app.installation = flatpakInstall.value(candidate.flatpakId);
            applications << app;
            continue;
        }
        const QString package = ownedBy.value(candidate.path);
        if (!package.isEmpty() && installed.contains(package)) {
            app.package = package;
            applications << app;
        }
    }

    QCollator collator;
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    std::sort(applications.begin(), applications.end(), [&collator](const Application &a, const Application &b) {
        return collator.compare(a.name, b.name) < 0;
    });

    m_model.setApplications(applications);
    ++m_revision;
    emit revisionChanged();
    setBusy(false);
    if (!m_announce.isEmpty()) {
        setStatus(m_announce);
        m_announce.clear();
    } else {
        setStatus(tr("Ready"));
    }
}

QVariantMap Backend::details(int row) const {
    const QModelIndex filtered = m_filtered.index(row, 0);
    if (!filtered.isValid())
        return {};
    const Application app = m_model.applicationAt(m_filtered.mapToSource(filtered).row());
    return {{"name", app.name}, {"package", app.package}, {"source", app.flatpak ? 1 : 0},
            {"installation", app.installation}};
}

void Backend::remove(int row) {
    const QModelIndex filtered = m_filtered.index(row, 0);
    if (!filtered.isValid()) {
        setStatus(tr("No application selected"));
        return;
    }
    const QModelIndex source = m_filtered.mapToSource(filtered);
    const Application app = m_model.applicationAt(source.row());
    if (app.package.isEmpty())
        return;

    QString command;
    QStringList arguments;
    if (app.flatpak && app.installation != "system") {
        command = m_flatpak;
        arguments = {"uninstall", "-y", app.package};
    } else if (app.flatpak) {
        command = m_pkexec;
        arguments = {m_flatpak, "uninstall", "-y", app.package};
    } else {
        command = m_pkexec;
        arguments = {m_pacman, "-Rns", "--noconfirm", app.package};
    }
    if (command.isEmpty()) {
        setStatus(tr("Cannot find pkexec"));
        return;
    }

    m_removingName = app.name;
    m_removing = true;
    m_locker = std::make_unique<QEventLoopLocker>();
    setError({});
    setStatus(tr("Removing %1…").arg(app.name));
    m_remove.start(command, arguments);
}
