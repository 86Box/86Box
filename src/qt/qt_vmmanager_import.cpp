/*
 * 86Box VM Manager - import a copy of an existing machine
 */
#include "qt_vmmanager_addmachine.hpp"
#include "qt_vmmanager_storage.hpp"
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFontDatabase>
#include <QFormLayout>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressDialog>
#include <QPushButton>
#include <QTemporaryDir>

extern "C" {
#include <86box/86box.h>
}

namespace {
using Pages = VMManagerAddMachine;

QDir library(const QWizard *wizard)
{
#ifdef CUSTOM_SYSTEM_LOCATION
    return QDir(wizard->field("systemLocation").toString());
#else
    Q_UNUSED(wizard)
    return QDir(vmm_path);
#endif
}

QString destination(const QWizard *wizard)
{
    return library(wizard).absoluteFilePath(wizard->field("systemName").toString());
}

class ImportSource final : public QWizardPage {
public:
    enum Mode { Folder, File, Paste };
    QComboBox *mode = new QComboBox;
    QLineEdit *path = new QLineEdit;
    QPlainTextEdit *text = new QPlainTextEdit;
    QByteArray config;
    QDir root;
    QStringList directories, files;
    qint64 bytes = 0;

    ImportSource()
    {
        setTitle(tr("Import machine"));
        setSubTitle(tr("Choose a machine folder or an existing configuration."));
        auto *layout = new QVBoxLayout(this);
        auto *form = new QFormLayout;
        mode->addItems({ tr("Machine folder"), tr("Configuration file"), tr("Paste configuration") });
        form->addRow(tr("&Source:"), mode);
        auto *browse = new QPushButton(tr("&Browse…"));
        auto *pathRow = new QHBoxLayout;
        pathRow->addWidget(path);
        pathRow->addWidget(browse);
        auto *label = new QLabel;
        label->setBuddy(path);
        form->addRow(label, pathRow);
        layout->addLayout(form);
        text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        layout->addWidget(text, 1);
        auto *hint = new QLabel;
        hint->setWordWrap(true);
        layout->addWidget(hint);
        layout->addStretch();
        auto updateMode = [=] {
            const bool folder = mode->currentIndex() == Folder;
            const bool paste = mode->currentIndex() == Paste;
            label->setText(folder ? tr("&Folder:") : tr("&File:"));
            label->setVisible(!paste);
            path->setVisible(!paste);
            browse->setVisible(!paste);
            text->setVisible(paste);
            path->clear();
            hint->setText(folder ? tr("The folder must contain 86box.cfg. All files and subfolders will be copied.")
                                 : tr("Only the configuration will be imported. Disk images will stay in their original locations."));
            emit completeChanged();
        };
        connect(mode, qOverload<int>(&QComboBox::currentIndexChanged), this, updateMode);
        connect(path, &QLineEdit::textChanged, this, &QWizardPage::completeChanged);
        connect(text, &QPlainTextEdit::textChanged, this, &QWizardPage::completeChanged);
        connect(browse, &QPushButton::clicked, this, [this] {
            const auto selected = mode->currentIndex() == Folder
                ? QFileDialog::getExistingDirectory(this, tr("Choose machine folder"))
                : QFileDialog::getOpenFileName(this, tr("Choose configuration file"), {}, tr("86Box configuration files (*.cfg)"));
            if (!selected.isEmpty())
                path->setText(QDir::toNativeSeparators(selected));
        });
        updateMode();
    }

    bool isComplete() const override
    {
        return mode->currentIndex() == Paste ? !text->document()->isEmpty() : !path->text().trimmed().isEmpty();
    }

    bool validatePage() override
    {
        const auto fail = [this](const QString &message) {
            QMessageBox::warning(this, tr("Cannot import machine"), message);
            return false;
        };
        const bool folder = mode->currentIndex() == Folder;
        const QFileInfo source(path->text().trimmed());
        QString name;
        if (mode->currentIndex() == Paste) {
            config = text->toPlainText().toUtf8();
            name = tr("Imported machine");
        } else {
            root = folder ? QDir(source.canonicalFilePath()) : source.absoluteDir();
            QFileInfo cfg(folder ? root.filePath(CONFIG_FILE) : source.absoluteFilePath());
            QFile file(cfg.filePath());
            if ((folder && (!source.isDir() || source.canonicalFilePath().isEmpty())) ||
                !cfg.isFile() || cfg.isSymLink() || !file.open(QIODevice::ReadOnly))
                return fail(tr("Could not read %1.").arg(QDir::toNativeSeparators(cfg.filePath())));
            config = file.read(16 * 1024 * 1024);
            if (!file.atEnd() || file.error() != QFile::NoError)
                return fail(tr("Could not load the configuration file."));
            name = folder || cfg.fileName().compare(CONFIG_FILE, Qt::CaseInsensitive) == 0
                ? root.dirName() : cfg.completeBaseName();
        }
        static const QRegularExpression machine(R"((?im)^\h*\[Machine\]\h*\r?$)");
        static const QRegularExpression setting(R"((?im)^\h*machine\h*=\h*\S+)");
        const QString contents = QString::fromUtf8(config);
        if (config.contains('\0') || !contents.contains(machine) || !contents.contains(setting))
            return fail(tr("The configuration must specify a machine in the [Machine] section."));

        directories.clear();
        files.clear();
        bytes = config.size();
        if (folder) {
            directories << QString();
            for (int i = 0; i < directories.size(); ++i) {
                QDir dir(root.filePath(directories.at(i)));
                if (!dir.isReadable())
                    return fail(tr("Cannot read %1.").arg(dir.path()));
                const auto entries = dir.entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
                for (const auto &entry : entries) {
                    const auto relative = root.relativeFilePath(entry.absoluteFilePath());
                    if (entry.isSymLink() || (!entry.isDir() && !entry.isFile())
#if QT_VERSION >= QT_VERSION_CHECK(6, 2, 0)
                        || entry.isJunction()
#endif
                    )
                        return fail(tr("The folder contains a link or special file: %1").arg(relative));
                    if (entry.isDir())
                        directories << relative;
                    else if (entry != QFileInfo(root.filePath(CONFIG_FILE))) {
                        files << relative;
                        bytes += entry.size();
                    }
                }
            }
        }
        if (name.isEmpty())
            name = tr("Imported machine");
        auto suggested = name;
        const auto dir = library(wizard());
        for (int i = 2; dir.exists(suggested); ++i)
            suggested = tr("%1 (%2)").arg(name).arg(i);
        setField("systemName", suggested);
        return true;
    }
};

class ImportReview final : public QWizardPage {
    ImportSource *source;
    QLabel *from = new QLabel, *to = new QLabel, *contents = new QLabel, *notice = new QLabel;
    QByteArray config;
public:
    explicit ImportReview(ImportSource *input) : source(input)
    {
        setTitle(tr("Review import"));
        setSubTitle(tr("A new machine will be created in your library."));
        auto *form = new QFormLayout(this);
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        for (auto *label : { from, to, contents, notice }) {
            label->setTextFormat(Qt::PlainText);
            label->setWordWrap(true);
            label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        }
        form->addRow(tr("Source:"), from);
        form->addRow(tr("Destination:"), to);
        form->addRow(tr("Contents:"), contents);
        form->addRow(notice);
        auto *settings = new QCheckBox(tr("&Open settings after import"));
        registerField("openSettings", settings);
        form->addRow(settings);
    }

    void initializePage() override
    {
        from->setText(source->mode->currentIndex() == ImportSource::Paste ? tr("Pasted configuration") : source->path->text());
        const QDir target(destination(wizard()));
        to->setText(QDir::toNativeSeparators(target.path()));
        if (source->mode->currentIndex() == ImportSource::Folder) {
            QStringList external;
            config = VMManager::Storage::rebaseMedia(source->config, source->root, target, external);
            notice->setText(external.isEmpty() ? QString()
                : tr("Media outside the folder will not be copied. Writes can affect the original files (%1).")
                    .arg(QDir::toNativeSeparators(external.first()) + (external.size() > 1 ? "…" : "")));
            notice->setToolTip(external.join('\n'));
        } else {
            config = source->config;
            notice->setText(tr("Absolute paths still point to the original files. Check disk paths before starting the machine."));
            notice->setToolTip({});
        }
        notice->setVisible(!notice->text().isEmpty());
        contents->setText(source->files.isEmpty() ? tr("Configuration only")
            : tr("%1 files (%2)").arg(source->files.size() + 1).arg(QLocale().formattedDataSize(source->bytes)));
    }

    bool validatePage() override
    {
        const auto fail = [this](const QString &message) {
            QMessageBox::warning(this, tr("Import failed"), message);
            return false;
        };
        const auto parent = library(wizard());
        const auto target = destination(wizard());
        if (!parent.exists() || QFileInfo::exists(target))
            return fail(tr("Choose an unused machine name in an existing folder."));
        if (source->mode->currentIndex() == ImportSource::Folder) {
            const auto relative = source->root.relativeFilePath(parent.canonicalPath());
            if (!VMManager::Storage::outsideFolder(relative))
                return fail(tr("The destination cannot be inside the source folder."));
        }
        // Publish the machine only after its complete file tree is ready.
        QTemporaryDir stage(parent.absoluteFilePath(".import-XXXXXX"));
        if (!stage.isValid())
            return fail(stage.errorString());
        QDir temp(stage.path());
        for (const auto &dir : source->directories)
            if (!dir.isEmpty() && !temp.mkpath(dir))
                return fail(tr("Could not create %1.").arg(dir));
        QProgressDialog progress(tr("Copying files…"), tr("Cancel"), 0, 1000, this);
        progress.setWindowModality(Qt::WindowModal);
        progress.setMinimumDuration(350);
        progress.setAutoClose(false);
        progress.setAutoReset(false);
        progress.setValue(0);
        qint64 copied = 0;
        QByteArray buffer(1024 * 1024, Qt::Uninitialized);
        for (const auto &file : source->files) {
            QFile in(source->root.filePath(file)), out(temp.filePath(file));
            if (!in.open(QIODevice::ReadOnly) || !out.open(QIODevice::WriteOnly | QIODevice::NewOnly))
                return fail(tr("Could not copy %1.").arg(file));
            while (!in.atEnd()) {
                const auto n = in.read(buffer.data(), buffer.size());
                if (n <= 0 || out.write(buffer.constData(), n) != n)
                    return fail(tr("Could not copy %1.").arg(file));
                copied += n;
                progress.setValue(qMin(999, int(1000.0 * copied / source->bytes)));
                if (progress.wasCanceled())
                    return false;
            }
            if (in.error() != QFile::NoError || !out.flush() || out.size() != in.size())
                return fail(tr("Could not finish copying %1.").arg(file));
        }
        QFile cfg(temp.filePath(CONFIG_FILE));
        if (!cfg.open(QIODevice::WriteOnly | QIODevice::NewOnly) ||
            cfg.write(config) != config.size() || !cfg.flush())
            return fail(cfg.errorString());
        cfg.close();
        if (!QDir().rename(stage.path(), target))
            return fail(tr("Could not create %1.").arg(target));
        stage.setAutoRemove(false);
        return true;
    }
};
}

VMManagerImportMachine::VMManagerImportMachine(QWidget *parent) : QWizard(parent)
{
    auto *source = new ImportSource;
    auto *name = new NameAndLocationPage;
    name->setTitle(tr("Import machine"));
    name->setSubTitle(tr("Choose a name for the imported machine."));
    setPage(Pages::Page_Source, source);
    setPage(Pages::Page_NameAndLocation, name);
    setPage(Pages::Page_Conclusion, new ImportReview(source));
    configureMachineWizard(*this);
    const QIcon icon(":/menuicons/qt/icons/import_vm.ico");
    setWindowIcon(icon);
    setPixmap(LogoPixmap, icon.pixmap(40, 40));
    setWindowTitle(tr("Import machine"));
    setButtonText(FinishButton, tr("&Import"));
}

QString VMManagerImportMachine::configPath() const
{
    return QDir(destination(this)).absoluteFilePath(CONFIG_FILE);
}
