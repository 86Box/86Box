#ifndef QT_FILEFIELD_HPP
#define QT_FILEFIELD_HPP

#include <QWidget>

namespace Ui {
class FileField;
}

class QAction;

class FileField : public QWidget {
    Q_OBJECT

public:
    explicit FileField(QWidget *parent = nullptr);
    ~FileField();

    QString fileName() const { return fileName_; }
    void    setFileName(const QString &fileName);

    void    setFilter(const QString &filter) { filter_ = filter; }
    QString selectedFilter() const { return selectedFilter_; }
    void    setselectedFilter(const QString &selectedFilter) { selectedFilter_ = selectedFilter; }

    void setCreateFile(bool createFile) { createFile_ = createFile; }
    bool createFile() { return createFile_; }

    void setDirectory(bool directory) { directory_ = directory; }
    bool directory() const { return directory_; }

    /* Shows an icon in the field with this text, or none if it is empty. */
    void setWarning(const QString &warning);

signals:
    void fileSelected(const QString &fileName, bool precheck = false);
    void fileTextEntered(const QString &fileName, bool precheck = false);

private slots:
    void on_pushButton_clicked();

private:
    Ui::FileField *ui;
    QString        fileName_;
    QString        selectedFilter_;
    QString        filter_;
    bool           createFile_ = false;
    bool           directory_  = false;
    QAction       *warning_    = nullptr;
};

#endif // QT_FILEFIELD_HPP
