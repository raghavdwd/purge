#include "backend.h"

#include <QCollator>
#include <QDir>
#include <QDirIterator>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QUrl>

#include <algorithm>

namespace {

QString execExecutable(const QString &exec);

// Desktop entries are INI-like, but only the untranslated, plain keys matter
// here: the localized Name[da] lines must not win over Name.
Backend::Candidate readDesktopFile(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};

    QString name, icon, comment, exec, flatpakId;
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
        else if (key == "Comment" && comment.isEmpty())
            comment = value;
        else if (key == "Exec" && exec.isEmpty())
            exec = value;
        else if (key == "X-Flatpak" && flatpakId.isEmpty())
            flatpakId = value;
        else if ((key == "NoDisplay" || key == "Hidden") && value.compare("true", Qt::CaseInsensitive) == 0)
            hidden = true;
    }
    if (hidden || name.isEmpty() || exec.isEmpty())
        return {};

    // A launcher whose executable is an AppImage file belongs to that file,
    // not to a package: Gear Lever and AppImageLauncher write these.
    QString appImagePath;
    const QString executable = execExecutable(exec);
    if (executable.endsWith(".appimage", Qt::CaseInsensitive)) {
        const QString resolved = QDir::isAbsolutePath(executable)
                                       ? executable
                                       : QFileInfo(path).absolutePath() + '/' + executable;
        if (QFileInfo::exists(resolved))
            appImagePath = QFileInfo(resolved).absoluteFilePath();
    }

    Backend::Candidate candidate;
    candidate.name = name;
    candidate.iconName = icon;
    candidate.comment = comment;
    candidate.path = path;
    candidate.flatpakId = flatpakId;
    candidate.appImagePath = appImagePath;
    if (!executable.isEmpty()) {
        const QString resolved = QDir::isAbsolutePath(executable)
                                      ? executable
                                      : QFileInfo(path).absolutePath() + '/' + executable;
        candidate.executablePath = QFileInfo(resolved).absoluteFilePath();
    }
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

// Sizes and extensions in the order a window wants them: the vector first,
// then the largest bitmaps, so a small row icon downscales from the best art.
QString resolveIconFile(const QString &name, const QStringList &directories) {
    if (name.isEmpty())
        return {};
    if (QDir::isAbsolutePath(name))
        return QFileInfo::exists(name) ? name : QString();

    static const QStringList sizes{"scalable", "512x512", "256x256", "128x128", "96x96",
                                   "64x64", "48x48", "32x32", "24x24", "16x16"};
    static const QStringList extensions{".svg", ".png", ".xpm"};
    for (const QString &base : directories) {
        for (const QString &themeDir : QDir(base).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            for (const QString &size : sizes)
                for (const QString &extension : extensions) {
                    const QString path = base + '/' + themeDir + '/' + size + "/apps/" + name + extension;
                    if (QFileInfo::exists(path))
                        return path;
                }
        }
        for (const QString &extension : extensions) {
            const QString path = base + "/pixmaps/" + name + extension;
            if (QFileInfo::exists(path))
                return path;
        }
    }
    return {};
}

// The executable a launcher runs: its first token, quoted paths kept whole,
// with a leading "env" and its VAR=value words skipped.
QString execExecutable(const QString &exec) {
    QString rest = exec.trimmed();
    for (int i = 0; i < 4 && !rest.isEmpty(); ++i) {
        QString token;
        qsizetype used = 0;
        if (rest.startsWith('"')) {
            const qsizetype end = rest.indexOf('"', 1);
            token = end > 0 ? rest.mid(1, end - 1) : rest.mid(1);
            used = end > 0 ? end + 1 : rest.size();
        } else {
            token = rest.section(' ', 0, 0).section('\t', 0, 0);
            used = token.size();
        }
        if (token == "env" || (token.contains('=') && !token.contains('/'))) {
            rest = rest.mid(used).trimmed();
            continue;
        }
        return token;
    }
    return {};
}

QString formatSize(qint64 bytes) {
    const QLocale locale;
    if (bytes < 1024)
        return QString("%1 B").arg(locale.toString(bytes));
    if (bytes < 1024 * 1024)
        return QString("%1 KiB").arg(locale.toString(bytes / 1024.0, 'f', 1));
    if (bytes < static_cast<qint64>(1024) * 1024 * 1024)
        return QString("%1 MiB").arg(locale.toString(bytes / (1024.0 * 1024), 'f', 1));
    return QString("%1 GiB").arg(locale.toString(bytes / (1024.0 * 1024 * 1024), 'f', 1));
}

// "T3-Code-x86_64.AppImage" becomes "T3 Code": extension, architecture and
// version tails are packaging noise, not part of the app's name.
QString humanAppImageName(const QString &fileName) {
    QString base = fileName;
    const qsizetype dot = base.lastIndexOf('.');
    if (dot > 0 && base.mid(dot + 1).compare("appimage", Qt::CaseInsensitive) == 0)
        base = base.left(dot);
    static const QRegularExpression arch(R"re([\s_-]+(x86_64|x64|amd64|aarch64|arm64|linux64)\s*$)re",
                                          QRegularExpression::CaseInsensitiveOption);
    base.replace(arch, "");
    static const QRegularExpression version(R"re([\s_-]+v?\d+(\.\d+)+.*$)re");
    base.replace(version, "");
    base.replace('_', ' ').replace('-', ' ');
    base = base.simplified();
    return base.isEmpty() ? fileName : base;
}

QString versionFromFileName(const QString &fileName) {
    static const QRegularExpression version(R"re((\d+\.\d+(?:\.\d+)?))re");
    const auto match = version.match(fileName);
    return match.hasMatch() ? match.captured(1) : QString();
}

// "my-app-1.2.3.tar.gz" becomes "my-app-1.2.3": every archive suffix is
// packaging, stripped one at a time so ".tar.gz" leaves no stub behind.
QString archiveBaseName(const QString &fileName) {
    static const QStringList suffixes{".tar.gz", ".tar.xz", ".tar.bz2", ".tgz", ".tar", ".zip"};
    QString base = fileName;
    bool stripped = true;
    while (stripped) {
        stripped = false;
        for (const QString &suffix : suffixes) {
            if (base.endsWith(suffix, Qt::CaseInsensitive)) {
                base.chop(suffix.size());
                stripped = true;
                break;
            }
        }
    }
    return base;
}

bool pathEscapes(const QString &path) {
    if (path.startsWith('/'))
        return true;
    return path.split('/').contains("..");
}

// An archive is safe to unpack when no entry and no link target leaves
// the directory it is unpacked into.
bool archiveIsSafe(const QStringList &entries, const QStringList &linkTargets) {
    for (const QString &entry : entries)
        if (pathEscapes(entry))
            return false;
    for (const QString &target : linkTargets)
        if (pathEscapes(target))
            return false;
    return true;
}

// Desktop Exec quoting: paths with spaces or shell-ish characters are
// double-quoted with the spec's escapes.
QString desktopExec(const QString &executable) {
    if (!executable.contains(' ') && !executable.contains('"') && !executable.contains('$'))
        return executable;
    QString escaped = executable;
    escaped.replace('\\', "\\\\").replace('"', "\\\"").replace('$', "\\$").replace('`', "\\`");
    return '"' + escaped + '"';
}

// The app id a .flatpakref file names, for the confirm sheet. Flatpak
// itself reads the rest (branch, origin) at install time.
QString readFlatpakRefName(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    bool inSection = false;
    while (!file.atEnd()) {
        const QString line = QString::fromUtf8(file.readLine()).trimmed();
        if (line.startsWith('[')) {
            inSection = line == "[Flatpak Ref]";
            continue;
        }
        if (!inSection)
            continue;
        const qsizetype equals = line.indexOf('=');
        if (equals > 0 && line.left(equals).trimmed() == "Name")
            return line.mid(equals + 1).trimmed();
    }
    return {};
}

qint64 dirSize(const QString &path) {
    qint64 total = 0;
    QDirIterator it(path, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        total += it.fileInfo().size();
    }
    return total;
}

QString cleanSize(const QString &size) {
    // Flatpak reports sizes with a non-breaking space before the unit.
    return QString(size).replace(QChar(0xA0), ' ').trimmed();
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
        return app.iconPath;
    case IconUrlRole:
        return app.iconPath.isEmpty() ? QString() : QUrl::fromLocalFile(app.iconPath).toString();
    case PackageRole:
        return app.package;
    case SourceRole:
        return app.appImage ? 2 : app.archive ? 3 : app.flatpak ? 1 : 0;
    case InstallationRole:
        return app.installation;
    case DescriptionRole:
        return app.description;
    case VersionRole:
        return app.version;
    case SizeRole:
        return app.size;
    case RequiredByRole:
        return app.requiredBy;
    case InstalledRole:
        return app.installed;
    default:
        return {};
    }
}

QHash<int, QByteArray> ApplicationModel::roleNames() const {
    return {{NameRole, "name"}, {IconRole, "icon"}, {IconUrlRole, "iconUrl"}, {PackageRole, "packageName"},
            {SourceRole, "source"}, {InstallationRole, "installation"}, {DescriptionRole, "description"},
            {VersionRole, "version"}, {SizeRole, "size"}, {RequiredByRole, "requiredBy"},
            {InstalledRole, "installed"}};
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
                 const QString &pkexec, const QString &iconDirectories, const QString &appImageDirectories,
                 FilePicker *picker, const QString &tar, const QString &unzip, const QString &cp,
                 const QString &archiveDirectory, const QString &flatpakExportsDirectory, QObject *parent)
    : QObject(parent),
      m_pacman(tool("pacman", pacman)),
      m_flatpak(tool("flatpak", flatpak)),
      m_pkexec(tool("pkexec", pkexec)),
      m_tar(tool("tar", tar)),
      m_unzip(tool("unzip", unzip)),
      m_cp(tool("cp", cp)),
      m_directories(desktopDirectories.isEmpty() ? Backend::desktopDirectories()
                                                  : desktopDirectories.split(':', Qt::SkipEmptyParts)),
      m_icons(iconDirectories.isEmpty() ? Backend::iconDirectories()
                                         : iconDirectories.split(':', Qt::SkipEmptyParts)),
      // A caller who points at fake desktop folders is testing, and gets no
      // loose AppImages from the real home unless they ask for some.
      m_appImageDirectories(!appImageDirectories.isEmpty() ? appImageDirectories.split(':', Qt::SkipEmptyParts)
                                                           : desktopDirectories.isEmpty()
                                                                 ? Backend::defaultAppImageDirectories()
                                                                 : QStringList{}),
      m_appsDirectory(appImageDirectories.isEmpty()
                            ? QDir::homePath() + "/Applications"
                            : appImageDirectories.split(':', Qt::SkipEmptyParts).first()),
      m_archiveRoot(archiveDirectory.isEmpty() ? QDir::homePath() + "/.local/share/purge" : archiveDirectory),
      m_flatpakExports(flatpakExportsDirectory.isEmpty()
                             ? QDir::homePath() + "/.local/share/flatpak/exports/share/applications"
                             : flatpakExportsDirectory),
      m_picker(picker) {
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
            // The launcher link Purge made for a user Flatpak goes with it.
            if (!m_removingPackage.isEmpty()) {
                const QString link = userApplicationsDirectory() + "/" + m_removingPackage + ".desktop";
                const QFileInfo linkInfo(link);
                if (linkInfo.isSymLink()
                    && QFileInfo(linkInfo.symLinkTarget()).absoluteFilePath().startsWith(m_flatpakExports))
                    QFile::remove(link);
                m_removingPackage.clear();
            }
            setError({});
            refresh();
            // After the refresh, so the scan it may still deliver while
            // waiting cannot claim the announcement meant for the new one.
            m_announce = tr("Removed %1").arg(name);
        } else {
            setStatus(tr("Could not remove %1").arg(name));
            setError(error.isEmpty() ? output : error);
        }
    });
    // A command that cannot start still finishes the work and lets the window close.
    connect(&m_remove, &QProcess::errorOccurred, this, [this] {
        m_removingPackage.clear();
        if (!m_removing)
            return;
        const QString name = m_removingName;
        m_removing = false;
        m_locker.reset();
        setStatus(tr("Could not remove %1").arg(name));
        setError(m_remove.errorString());
    });
    if (m_picker) {
        connect(m_picker, &FilePicker::fileSelected, this, [this](const QUrl &url) {
            prepareInstall(url.toLocalFile());
        });
        connect(m_picker, &FilePicker::failed, this, [this](const QString &message) { setError(message); });
    }
    connect(&m_list, &QProcess::finished, this, [this](int code, QProcess::ExitStatus exit) {
        onListFinished(code, exit);
    });
    connect(&m_list, &QProcess::errorOccurred, this, [this] {
        if (m_preparing.type != 2)
            return;
        const QString name = m_preparing.name;
        m_preparing = PendingInstall{};
        m_locker.reset();
        setBusy(false);
        setStatus(tr("Could not install %1").arg(name));
        setError(m_list.errorString());
    });
    connect(&m_install, &QProcess::finished, this, [this](int code, QProcess::ExitStatus exit) {
        onInstallProcessFinished(code, exit);
    });
    connect(&m_install, &QProcess::errorOccurred, this, [this] {
        if (m_installing.type >= 0)
            finishInstall(false, m_install.errorString());
    });
    connect(&m_install, &QProcess::readyReadStandardOutput, this, [this] {
        appendInstallLog(QString::fromUtf8(m_install.readAllStandardOutput()));
    });
    connect(&m_install, &QProcess::readyReadStandardError, this, [this] {
        appendInstallLog(QString::fromUtf8(m_install.readAllStandardError()));
    });
    m_progressTimer.setInterval(200);
    connect(&m_progressTimer, &QTimer::timeout, this, [this] { updateInstallProgress(); });
    refresh();
}

Backend::~Backend() {
    disconnect(&m_explicit);
    disconnect(&m_owned);
    disconnect(&m_info);
    disconnect(&m_flatpaks);
    disconnect(&m_remove);
    disconnect(&m_list);
    disconnect(&m_install);
    m_progressTimer.stop();
    for (QProcess *process : {&m_explicit, &m_owned, &m_info, &m_flatpaks, &m_remove, &m_list, &m_install})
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

QStringList Backend::iconDirectories() {
    QStringList directories;
    for (const QString &location : QStandardPaths::standardLocations(QStandardPaths::GenericDataLocation))
        directories << location + "/icons";
    directories << QDir::homePath() + "/.local/share/flatpak/exports/share/icons"
                << "/var/lib/flatpak/exports/share/icons";
    directories.removeDuplicates();
    return directories;
}

QStringList Backend::defaultAppImageDirectories() {
    return {QDir::homePath() + "/Applications", QDir::homePath() + "/AppImages",
            QDir::homePath() + "/Downloads"};
}

QString Backend::resolveIcon(const QString &name, const QStringList &directories) {
    return resolveIconFile(name, directories);
}

QVector<Backend::Candidate> Backend::readCandidates(const QStringList &directories,
                                                     const QStringList &appImageDirectories) {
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

    // AppImages with no launcher still count as installed apps. The ones a
    // launcher already covers are skipped, so nothing is listed twice.
    QSet<QString> linked;
    for (const Candidate &candidate : candidates)
        if (!candidate.appImagePath.isEmpty()) {
            linked.insert(QFileInfo(candidate.appImagePath).absoluteFilePath());
            linked.insert(QFileInfo(candidate.appImagePath).canonicalFilePath());
        }
    for (const QString &directory : appImageDirectories) {
        for (const QFileInfo &file : QDir(directory).entryInfoList(QDir::Files, QDir::Name)) {
            if (!file.fileName().endsWith(".appimage", Qt::CaseInsensitive))
                continue;
            if (linked.contains(file.absoluteFilePath()) || linked.contains(file.canonicalFilePath()))
                continue;
            Candidate candidate;
            candidate.name = humanAppImageName(file.fileName());
            candidate.path = file.absoluteFilePath();
            candidate.appImagePath = file.absoluteFilePath();
            candidate.loose = true;
            candidates << candidate;
        }
    }
    return candidates;
}

QHash<QString, Backend::Info> Backend::parsePacmanInfo(const QString &text) {
    QHash<QString, Info> result;
    QString name;
    Info info;
    auto flush = [&] {
        if (!name.isEmpty())
            result.insert(name, info);
        name.clear();
        info = Info{};
    };
    for (const QString &line : text.split('\n')) {
        if (line.trimmed().isEmpty()) {
            flush();
            continue;
        }
        const qsizetype colon = line.indexOf(':');
        if (colon < 0)
            continue;
        const QString key = line.left(colon).trimmed();
        const QString value = line.mid(colon + 1).trimmed();
        if (key == "Name") {
            flush();
            name = value;
        } else if (key == "Version") {
            info.version = value;
        } else if (key == "Description") {
            info.description = value;
        } else if (key == "Installed Size") {
            info.size = cleanSize(value);
        } else if (key == "Required By") {
            info.requiredBy = value == "None" ? QString() : value;
        } else if (key == "Install Date") {
            info.installed = value;
        }
    }
    flush();
    return result;
}

void Backend::refresh() {
    // A refresh during a scan replaces it; old replies are ignored by their
    // generation, but the processes have to be released first.
    for (QProcess *process : {&m_explicit, &m_owned, &m_info, &m_flatpaks}) {
        disconnect(process);
        if (process->state() != QProcess::NotRunning) {
            process->kill();
            process->waitForFinished(1000);
        }
    }

    m_candidates = readCandidates(m_directories, m_appImageDirectories);
    m_explicitDone = m_ownedDone = m_infoDone = m_flatpaksDone = false;
    m_explicitText.clear();
    m_ownedText.clear();
    m_infoText.clear();
    m_flatpakText.clear();
    setError({});
    setBusy(true);
    setStatus(tr("Scanning applications…"));

    if (m_pacman.isEmpty()) {
        setStatus(tr("Cannot find pacman"));
        setBusy(false);
        m_model.setApplications({});
        return;
    }

    ++m_generation;
    const int generation = m_generation;
    m_scanPending = m_flatpak.isEmpty() ? 2 : 3;

    // Each query reports once, whichever comes first, and the list is built
    // when the last one is in. None of them blocks the GUI.
    auto hook = [this, generation](QProcess *process, QString *target, bool *done) {
        connect(process, &QProcess::finished, this,
                [this, process, target, done, generation] { countFinished(process, target, done, generation); },
                Qt::SingleShotConnection);
        connect(process, &QProcess::errorOccurred, this,
                [this, process, target, done, generation] { countFinished(process, target, done, generation); },
                Qt::SingleShotConnection);
    };
    hook(&m_explicit, &m_explicitText, &m_explicitDone);
    hook(&m_owned, &m_ownedText, &m_ownedDone);
    hook(&m_info, &m_infoText, &m_infoDone);
    if (!m_flatpak.isEmpty())
        hook(&m_flatpaks, &m_flatpakText, &m_flatpaksDone);

    m_explicit.start(m_pacman, {"-Qqe"});

    QStringList paths;
    for (const Candidate &candidate : m_candidates)
        paths << candidate.path;
    m_owned.start(m_pacman, QStringList{"-Qo"} << paths);

    if (!m_flatpak.isEmpty())
        m_flatpaks.start(m_flatpak, {"list", "--app", "--columns=application,installation,version,size"});
}

void Backend::countFinished(QProcess *process, QString *target, bool *done, int generation) {
    if (*done || generation != m_generation)
        return;
    *done = true;
    *target = QString::fromUtf8(process->readAllStandardOutput());

    if (process == &m_explicit) {
        // The detail query needs the explicit list, so it takes over this
        // query's slot: one more pending, settled when it reports.
        const QStringList packages = target->split('\n', Qt::SkipEmptyParts);
        if (!packages.isEmpty()) {
            ++m_scanPending;
            m_info.start(m_pacman, QStringList{"-Qi"} << packages);
        }
    }
    if (--m_scanPending == 0)
        scanFinished();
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

    const QHash<QString, Info> pacmanInfo = parsePacmanInfo(m_infoText);

    struct FlatpakInfo {
        QString installation;
        QString version;
        QString size;
    };
    QHash<QString, FlatpakInfo> flatpakInfo;
    for (const QString &line : m_flatpakText.split('\n', Qt::SkipEmptyParts)) {
        const QString id = line.section('\t', 0, 0).trimmed();
        if (!id.isEmpty())
            flatpakInfo.insert(id, {line.section('\t', 1, 1).trimmed(), line.section('\t', 2, 2).trimmed(),
                                    cleanSize(line.section('\t', 3, 3))});
    }

    QVector<Application> applications;
    for (const Candidate &candidate : m_candidates) {
        Application app;
        app.name = candidate.name;
        app.iconPath = resolveIcon(candidate.iconName, m_icons);
        app.desktopFile = candidate.path;
        app.description = candidate.comment;
        if (!candidate.appImagePath.isEmpty()) {
            // An AppImage carries everything it needs: its file is the app,
            // and its size and version are whatever the file itself reports.
            app.appImage = true;
            app.appImagePath = candidate.appImagePath;
            app.package = QFileInfo(candidate.appImagePath).fileName();
            app.version = versionFromFileName(app.package);
            app.size = formatSize(QFileInfo(candidate.appImagePath).size());
            applications << app;
            continue;
        }
        // An app Purge unpacked from an archive: its launcher runs the
        // extracted binary, so the install directory is the app.
        QString archiveSlug;
        if (!candidate.executablePath.isEmpty() && candidate.executablePath.startsWith(m_archiveRoot + '/'))
            archiveSlug = candidate.executablePath.mid(m_archiveRoot.size() + 1).section('/', 0, 0);
        if (!archiveSlug.isEmpty()) {
            app.archive = true;
            app.archivePath = m_archiveRoot + '/' + archiveSlug;
            app.package = archiveSlug;
            applications << app;
            continue;
        }
        if (!candidate.flatpakId.isEmpty() && flatpakInfo.contains(candidate.flatpakId)) {
            const FlatpakInfo &info = flatpakInfo.value(candidate.flatpakId);
            app.flatpak = true;
            app.package = candidate.flatpakId;
            app.installation = info.installation;
            app.version = info.version;
            app.size = info.size;
            applications << app;
            continue;
        }
        const QString package = ownedBy.value(candidate.path);
        if (!package.isEmpty() && installed.contains(package)) {
            app.package = package;
            const Info info = pacmanInfo.value(package, Info{});
            app.version = info.version;
            app.size = info.size;
            app.requiredBy = info.requiredBy;
            app.installed = info.installed;
            if (!info.description.isEmpty())
                app.description = info.description;
            applications << app;
        }
    }

    for (const Application &app : applications)
        linkFlatpakLauncher(app);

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
    return {{"name", app.name},
            {"package", app.package},
            {"source", app.appImage ? 2 : app.archive ? 3 : app.flatpak ? 1 : 0},
            {"installation", app.installation}, {"description", app.description}, {"version", app.version},
            {"size", app.size}, {"requiredBy", app.requiredBy}, {"installed", app.installed},
            {"appImage", app.appImagePath}, {"archiveDir", app.archivePath},
            {"iconUrl", app.iconPath.isEmpty() ? QString() : QUrl::fromLocalFile(app.iconPath).toString()}};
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

    if (app.appImage) {
        removeAppImage(app);
        return;
    }
    if (app.archive) {
        removeArchive(app);
        return;
    }

    if (app.flatpak)
        m_removingPackage = app.package;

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

QString Backend::userApplicationsDirectory() const {
    for (const QString &directory : m_directories)
        if (directory.startsWith(QDir::homePath()))
            return directory;
    return m_directories.isEmpty() ? QString() : m_directories.first();
}

// Link a user Flatpak's launcher into the user's applications directory.
// The Omarchy shell watches that directory from startup, but not the
// Flatpak exports directory — which may not even have existed then — so
// a freshly installed user Flatpak is invisible in the launcher until
// the shell restarts. The link follows the exports file, so updates and
// the uninstall cleanup above keep it honest.
void Backend::linkFlatpakLauncher(const Application &app) {
    if (!app.flatpak || app.installation != "user")
        return;
    const QString directory = userApplicationsDirectory();
    if (directory.isEmpty())
        return;
    const QString source = m_flatpakExports + "/" + app.package + ".desktop";
    const QString link = directory + "/" + app.package + ".desktop";
    if (!QFileInfo::exists(source))
        return;
    const QFileInfo linkInfo(link);
    if (linkInfo.isSymLink() || linkInfo.exists())
        return;
    QFile::link(source, link);
}

// An AppImage uninstall is deleting its file, plus the launcher that points
// at it when that launcher is the user's own. Most AppImages sit in the
// user's home and delete directly; one that does not (in /opt, say) goes
// through pkexec like a package removal.
void Backend::removeAppImage(const Application &app) {
    if (app.appImagePath.isEmpty()) {
        setStatus(tr("Could not remove %1").arg(app.name));
        return;
    }

    QStringList targets{app.appImagePath};
    if (!app.desktopFile.isEmpty()
        && (app.desktopFile.startsWith(QDir::homePath()) || QFileInfo(app.desktopFile).isWritable()))
        targets << app.desktopFile;

    QStringList failed;
    for (const QString &target : targets)
        if (!QFile::remove(target))
            failed << target;

    if (!QFileInfo::exists(app.appImagePath)) {
        setError({});
        refresh();
        m_announce = tr("Removed %1").arg(app.name);
        return;
    }
    if (m_pkexec.isEmpty()) {
        setStatus(tr("Could not remove %1").arg(app.name));
        setError(tr("Cannot find pkexec"));
        return;
    }

    m_removingName = app.name;
    m_removing = true;
    m_locker = std::make_unique<QEventLoopLocker>();
    setError({});
    setStatus(tr("Removing %1…").arg(app.name));
    m_remove.start(m_pkexec, QStringList{"rm", "-f"} << failed);
}

// Removing an archive-installed app deletes the directory Purge unpacked
// it into, plus its launcher when that launcher is the user's own. Most
// trees delete directly; pkexec is the fallback for what does not.
void Backend::removeArchive(const Application &app) {
    if (app.archivePath.isEmpty()) {
        setStatus(tr("Could not remove %1").arg(app.name));
        return;
    }

    QDir(app.archivePath).removeRecursively();
    if (!app.desktopFile.isEmpty()
        && (app.desktopFile.startsWith(QDir::homePath()) || QFileInfo(app.desktopFile).isWritable()))
        QFile::remove(app.desktopFile);

    if (!QDir(app.archivePath).exists()) {
        setError({});
        refresh();
        m_announce = tr("Removed %1").arg(app.name);
        return;
    }
    if (m_pkexec.isEmpty()) {
        setStatus(tr("Could not remove %1").arg(app.name));
        setError(tr("Cannot find pkexec"));
        return;
    }

    m_removingName = app.name;
    m_removing = true;
    m_locker = std::make_unique<QEventLoopLocker>();
    setError({});
    setStatus(tr("Removing %1…").arg(app.name));
    m_remove.start(m_pkexec, {"rm", "-rf", app.archivePath});
}

QString Backend::slugify(const QString &name) {
    static const QRegularExpression nonAlphanumeric("[^a-z0-9]+");
    QString slug = name.toLower().replace(nonAlphanumeric, "-");
    while (slug.startsWith('-'))
        slug.remove(0, 1);
    while (slug.endsWith('-'))
        slug.chop(1);
    return slug.isEmpty() ? "app" : slug;
}

QVariantMap Backend::pendingInstall() const {
    if (!m_hasPending)
        return {};
    return {{"path", m_pending.path}, {"type", m_pending.type}, {"name", m_pending.name},
            {"slug", m_pending.slug}, {"size", m_pending.size}, {"destination", m_pending.destination},
            {"replace", m_pending.replace}};
}

void Backend::setPending(const PendingInstall &pending) {
    m_pending = pending;
    m_hasPending = true;
    emit pendingInstallChanged();
}

void Backend::clearPending() {
    m_pending = PendingInstall{};
    m_hasPending = false;
    emit pendingInstallChanged();
}

void Backend::pickInstallFile() {
    if (m_picker)
        m_picker->openFile(tr("Install a file"));
}

void Backend::cancelInstall() {
    if (m_installing.type >= 0) {
        // Killing the process lands in the failure path, whose cleanup
        // removes whatever the half-finished install left behind.
        m_installCancelled = true;
        m_install.kill();
        return;
    }
    clearPending();
}

void Backend::dismissInstallResult() {
    if (m_installing.type >= 0)
        return;
    m_installFailed = false;
    m_installName.clear();
    if (!m_installLog.isEmpty()) {
        m_installLog.clear();
        emit installLogChanged();
    }
    setInstallProgress(-1);
    emit installingChanged();
}

void Backend::setInstallProgress(double progress) {
    if (progress == m_installProgress)
        return;
    m_installProgress = progress;
    emit installProgressChanged();
}

void Backend::appendInstallLog(const QString &text) {
    if (text.isEmpty())
        return;
    if (m_installing.type == 1) {
        static const QRegularExpression percent(R"re((\d{1,3})%)re");
        auto matches = percent.globalMatch(text);
        int value = -1;
        while (matches.hasNext())
            value = matches.next().captured(1).toInt();
        if (value >= 0)
            setInstallProgress(std::min(value, 100) / 100.0);
    }
    QStringList lines = m_installLog.isEmpty() ? QStringList{} : m_installLog.split('\n');
    // Carriage returns are progress rewrites in place; each becomes a line
    // of its own in the log, capped so a chatty installer cannot balloon it.
    const QString normalized = QString(text).replace('\r', '\n');
    for (const QString &line : normalized.split('\n')) {
        if (line.isEmpty() || (!lines.isEmpty() && lines.last() == line))
            continue;
        lines << line;
    }
    while (lines.size() > 60)
        lines.removeFirst();
    const QString joined = lines.join('\n');
    if (joined != m_installLog) {
        m_installLog = joined;
        emit installLogChanged();
    }
}

void Backend::updateInstallProgress() {
    if (m_installing.type == 0 && m_installing.sizeBytes > 0) {
        const QFileInfo destination(m_installing.destination);
        if (destination.exists())
            setInstallProgress(std::min(1.0, destination.size() / static_cast<double>(m_installing.sizeBytes)));
    } else if (m_installing.type == 2 && m_installing.totalBytes > 0) {
        setInstallProgress(std::min(1.0, dirSize(m_installing.destination) / static_cast<double>(m_installing.totalBytes)));
    }
}

void Backend::prepareInstall(const QString &path) {
    if (path.isEmpty()) {
        // The window passes an empty path when more than one file lands.
        setError(tr("Drop one file to install it"));
        return;
    }
    const QFileInfo info(path);
    const QString fileName = info.fileName();
    if (!info.exists()) {
        setStatus(tr("Could not install %1").arg(fileName));
        setError(tr("Choose an AppImage, Flatpak or archive file"));
        return;
    }

    PendingInstall pending;
    pending.path = info.absoluteFilePath();
    pending.size = formatSize(info.size());
    pending.sizeBytes = info.size();
    const QString lower = fileName.toLower();

    if (lower.endsWith(".appimage")) {
        pending.type = 0;
        pending.name = humanAppImageName(fileName);
        pending.slug = slugify(pending.name);
        pending.destination = m_appsDirectory + "/" + fileName;
        pending.replace = QFileInfo::exists(pending.destination);
        setError({});
        setPending(pending);
        return;
    }
    if (lower.endsWith(".flatpakref")) {
        pending.type = 1;
        const QString refName = readFlatpakRefName(pending.path);
        pending.name = !refName.isEmpty() ? refName : humanAppImageName(fileName.left(fileName.size() - 11) + ".AppImage");
        pending.slug = slugify(pending.name);
        setError({});
        setPending(pending);
        return;
    }
    if (lower.endsWith(".flatpak")) {
        pending.type = 1;
        pending.name = humanAppImageName(fileName.left(fileName.size() - 8) + ".AppImage");
        pending.slug = slugify(pending.name);
        setError({});
        setPending(pending);
        return;
    }

    const bool zip = lower.endsWith(".zip");
    static const QStringList archiveSuffixes{".tar.gz", ".tar.xz", ".tar.bz2", ".tgz", ".tar", ".zip"};
    bool isArchive = false;
    for (const QString &suffix : archiveSuffixes)
        isArchive = isArchive || lower.endsWith(suffix);
    if (!isArchive) {
        setStatus(tr("Could not install %1").arg(fileName));
        setError(tr("Choose an AppImage, Flatpak or archive file"));
        return;
    }

    // An archive is listed before anything is offered: its entries decide
    // both whether it may be unpacked at all and where it will land.
    pending.type = 2;
    pending.name = humanAppImageName(archiveBaseName(fileName) + ".AppImage");
    pending.slug = slugify(pending.name);
    pending.destination = m_archiveRoot + "/" + pending.slug;
    pending.replace = QDir(pending.destination).exists();

    const QString toolPath = zip ? m_unzip : m_tar;
    if (toolPath.isEmpty()) {
        setStatus(tr("Could not install %1").arg(pending.name));
        setError(zip ? tr("Cannot find unzip") : tr("Cannot find tar"));
        return;
    }

    m_preparing = pending;
    m_listEntries.clear();
    m_listStage = 0;
    setError({});
    setBusy(true);
    setStatus(tr("Inspecting %1…").arg(pending.name));
    m_locker = std::make_unique<QEventLoopLocker>();
    if (zip)
        m_list.start(toolPath, {"-Z1", pending.path});
    else
        m_list.start(toolPath, {"-tf", pending.path});
}

void Backend::onListFinished(int code, QProcess::ExitStatus exit) {
    if (m_preparing.type != 2)
        return;
    auto fail = [this](const QString &detail) {
        const QString name = m_preparing.name;
        m_preparing = PendingInstall{};
        m_locker.reset();
        setBusy(false);
        setStatus(tr("Could not install %1").arg(name));
        setError(detail);
    };
    if (code != 0 || exit != QProcess::NormalExit) {
        QString detail = QString::fromUtf8(m_list.readAllStandardError()).trimmed();
        if (detail.isEmpty())
            detail = QString::fromUtf8(m_list.readAllStandardOutput()).trimmed();
        fail(detail.isEmpty() ? m_list.errorString() : detail);
        return;
    }

    const bool zip = m_preparing.path.toLower().endsWith(".zip");
    const QString output = QString::fromUtf8(m_list.readAllStandardOutput());

    if (!zip && m_listStage == 0) {
        // Names first; a second pass collects link targets to check.
        m_listEntries = output.split('\n', Qt::SkipEmptyParts);
        for (QString &entry : m_listEntries)
            entry = entry.trimmed();
        m_listStage = 1;
        m_list.start(m_tar, {"-tvf", m_preparing.path});
        return;
    }

    QStringList linkTargets;
    if (!zip) {
        // The detailed listing doubles as the progress denominator: the
        // size column (fourth field) sums to everything extraction writes.
        qint64 total = 0;
        for (const QString &line : output.split('\n', Qt::SkipEmptyParts)) {
            if (line.contains(" -> "))
                linkTargets << line.section(" -> ", 1, 1).trimmed();
            const QStringList fields = line.split(' ', Qt::SkipEmptyParts);
            if (fields.size() > 3)
                total += fields[3].toLongLong();
        }
        m_preparing.totalBytes = total;
    } else {
        m_listEntries = output.split('\n', Qt::SkipEmptyParts);
        for (QString &entry : m_listEntries)
            entry = entry.trimmed();
    }

    if (!archiveIsSafe(m_listEntries, linkTargets)) {
        fail(tr("The archive contains unsafe paths"));
        return;
    }

    PendingInstall pending = m_preparing;
    m_preparing = PendingInstall{};
    m_locker.reset();
    setBusy(false);
    setPending(pending);
}

void Backend::install() {
    if (!m_hasPending || m_installing.type >= 0)
        return;
    m_installing = m_pending;
    m_installName = m_pending.name;
    clearPending();

    m_installFailed = false;
    m_installCancelled = false;
    if (!m_installLog.isEmpty()) {
        m_installLog.clear();
        emit installLogChanged();
    }
    const bool measurable = (m_installing.type == 0 && m_installing.sizeBytes > 0)
                            || (m_installing.type == 2 && m_installing.totalBytes > 0);
    setInstallProgress(measurable ? 0 : -1);
    if (measurable)
        m_progressTimer.start();
    emit installingChanged();

    setError({});
    setBusy(true);
    setStatus(tr("Installing %1…").arg(m_installing.name));
    m_locker = std::make_unique<QEventLoopLocker>();

    switch (m_installing.type) {
    case 0: {
        if (m_cp.isEmpty()) {
            finishInstall(false, tr("Cannot find cp"));
            return;
        }
        QDir().mkpath(m_appsDirectory);
        m_install.start(m_cp, {m_installing.path, m_installing.destination});
        return;
    }
    case 1: {
        if (m_flatpak.isEmpty()) {
            finishInstall(false, tr("Cannot find flatpak"));
            return;
        }
        QStringList arguments{"install", "--user", "-y"};
        if (m_installing.path.toLower().endsWith(".flatpakref"))
            arguments << "--from";
        m_install.start(m_flatpak, arguments << m_installing.path);
        return;
    }
    case 2: {
        const bool zip = m_installing.path.toLower().endsWith(".zip");
        const QString toolPath = zip ? m_unzip : m_tar;
        if (toolPath.isEmpty()) {
            finishInstall(false, zip ? tr("Cannot find unzip") : tr("Cannot find tar"));
            return;
        }
        QDir().mkpath(m_installing.destination);
        if (zip)
            m_install.start(toolPath, {"-q", "-o", m_installing.path, "-d", m_installing.destination});
        else
            m_install.start(toolPath, {"-xf", m_installing.path, "-C", m_installing.destination});
        return;
    }
    default:
        finishInstall(false, tr("Choose an AppImage, Flatpak or archive file"));
    }
}

void Backend::onInstallProcessFinished(int code, QProcess::ExitStatus exit) {
    if (m_installing.type < 0)
        return;
    const bool ok = code == 0 && exit == QProcess::NormalExit;
    const QString outText = QString::fromUtf8(m_install.readAllStandardOutput());
    const QString errText = QString::fromUtf8(m_install.readAllStandardError());
    appendInstallLog(outText);
    appendInstallLog(errText);
    QString detail = errText.trimmed();
    if (detail.isEmpty())
        detail = outText.trimmed();
    if (detail.isEmpty())
        detail = m_install.errorString();

    switch (m_installing.type) {
    case 0: {
        if (!ok) {
            QFile::remove(m_installing.destination);
            finishInstall(false, detail);
            return;
        }
        const QFileInfo destination(m_installing.destination);
        QFile::setPermissions(m_installing.destination,
                              destination.permissions() | QFile::ExeOwner | QFile::ExeGroup | QFile::ExeOther);
        const bool launcher = writeLauncher(m_installing.slug, m_installing.name, m_installing.destination,
                                            "application-x-executable", {});
        finishInstall(true, {}, launcher);
        return;
    }
    case 1:
        finishInstall(ok, detail);
        return;
    case 2: {
        if (!ok) {
            QDir(m_installing.destination).removeRecursively();
            finishInstall(false, detail);
            return;
        }
        finishInstall(true, {}, buildArchiveLauncher(m_installing.destination));
        return;
    }
    default:
        finishInstall(false, detail);
    }
}

void Backend::finishInstall(bool success, const QString &detail, bool withLauncher) {
    const QString name = m_installing.name;
    const bool cancelled = m_installCancelled && !success;
    m_installing = PendingInstall{};
    m_installCancelled = false;
    m_progressTimer.stop();
    m_locker.reset();
    setBusy(false);
    // A failure keeps the popup open with its log; success and cancel
    // close it (the window reacts to installingChanged).
    m_installFailed = !success && !cancelled;
    setInstallProgress(success ? 1.0 : cancelled ? -1.0 : m_installProgress);
    emit installingChanged();
    if (success) {
        m_installName.clear();
        setError({});
        refresh();
        // After the refresh: see the removal handler in the constructor.
        m_announce = withLauncher ? tr("Installed %1").arg(name) : tr("Installed %1 without a launcher").arg(name);
    } else if (cancelled) {
        m_installName.clear();
        // No refresh: the partial install was cleaned up by the failure
        // path, and the list did not change.
        setStatus(tr("Install cancelled"));
        setError({});
    } else {
        // No refresh: the list did not change, and a refresh would
        // overwrite the failure this status line is showing.
        setStatus(tr("Could not install %1").arg(name));
        setError(detail);
    }
}

bool Backend::writeLauncher(const QString &slug, const QString &name, const QString &executable,
                            const QString &icon, const QString &comment) {
    if (m_directories.isEmpty() || executable.isEmpty())
        return false;
    const QString directory = m_directories.first();
    QDir().mkpath(directory);
    auto oneLine = [](QString text) { return text.replace('\n', ' ').trimmed(); };

    QString content = "[Desktop Entry]\nType=Application\nName=" + oneLine(name) + "\n";
    if (!comment.isEmpty())
        content += "Comment=" + oneLine(comment) + "\n";
    content += "Exec=" + desktopExec(executable) + "\n";
    content += "Icon=" + oneLine(icon.isEmpty() ? QString("application-x-executable") : icon) + "\n";
    content += "Terminal=false\nCategories=Utility;\nStartupWMClass=" + slug + "\n";

    QFile file(directory + "/" + slug + ".desktop");
    if (!file.open(QIODevice::WriteOnly))
        return false;
    return file.write(content.toUtf8()) == content.toUtf8().size();
}

bool Backend::buildArchiveLauncher(const QString &destination) {
    // The shallowest desktop entry inside the archive is the app's own
    // launcher; reuse its name, comment and icon, with Exec rewritten to
    // the extracted file.
    QString desktopPath;
    {
        QDirIterator it(destination, QDirIterator::Subdirectories);
        int bestDepth = INT_MAX;
        while (it.hasNext()) {
            it.next();
            const QString path = it.filePath();
            if (!path.endsWith(".desktop", Qt::CaseInsensitive))
                continue;
            const int depth = path.count('/');
            if (depth < bestDepth) {
                bestDepth = depth;
                desktopPath = path;
            }
        }
    }

    auto findInTree = [&destination](const QString &baseName) {
        QString best;
        int bestDepth = INT_MAX;
        QDirIterator it(destination, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            it.next();
            if (it.fileName() != baseName)
                continue;
            const int depth = it.filePath().count('/');
            if (depth < bestDepth) {
                bestDepth = depth;
                best = it.filePath();
            }
        }
        return best;
    };

    if (!desktopPath.isEmpty()) {
        QString name, icon, comment, exec;
        QFile file(desktopPath);
        if (file.open(QIODevice::ReadOnly)) {
            while (!file.atEnd()) {
                const QString line = QString::fromUtf8(file.readLine()).trimmed();
                const qsizetype equals = line.indexOf('=');
                if (equals < 0)
                    continue;
                const QString key = line.left(equals).trimmed();
                const QString value = line.mid(equals + 1).trimmed();
                if (key == "Name" && name.isEmpty())
                    name = value;
                else if (key == "Icon" && icon.isEmpty())
                    icon = value;
                else if (key == "Comment" && comment.isEmpty())
                    comment = value;
                else if (key == "Exec" && exec.isEmpty())
                    exec = value;
            }
        }
        const QString token = execExecutable(exec);
        QString executable;
        if (!token.isEmpty()) {
            if (QDir::isAbsolutePath(token) && QFileInfo::exists(token))
                executable = token;
            else {
                const QString beside = QFileInfo(desktopPath).absolutePath() + "/" + token;
                executable = QFileInfo::exists(beside) ? beside : findInTree(QFileInfo(token).fileName());
            }
        }
        if (!executable.isEmpty())
            return writeLauncher(m_installing.slug, name.isEmpty() ? m_installing.name : name, executable, icon,
                                 comment);
        return false;
    }

    // No launcher inside: a lone executable at the top level is the app.
    QStringList executables;
    for (const QFileInfo &file : QDir(destination).entryInfoList(QDir::Files))
        if (file.isExecutable())
            executables << file.absoluteFilePath();
    if (executables.size() == 1)
        return writeLauncher(m_installing.slug, m_installing.name, executables.first(), {}, {});
    return false;
}
