#include "qt_settings_completer.hpp"

#ifndef QT_HARDDISKDIALOG_HPP
#define QT_HARDDISKDIALOG_HPP

#include <QDialog>

class QComboBox;

namespace Ui {
class HarddiskDialog;
}

class HarddiskDialog : public QDialog {
    Q_OBJECT

public:
    explicit HarddiskDialog(bool existing, QWidget *parent = nullptr);
    ~HarddiskDialog();

    bool     selectUnit(int bus, int unit);
    uint8_t  bus() const;
    uint8_t  channel() const;
    QString  fileName() const;
    uint32_t cylinders() const { return cylinders_; }
    uint32_t heads() const { return heads_; }
    uint32_t sectors() const { return sectors_; }
    uint32_t speed() const;

signals:
    void fileProgress(int i);

public slots:
    void accept() override;

private slots:
    void on_comboBoxType_currentIndexChanged(int index);
    void on_comboBoxSpeed_currentIndexChanged(int index);
    void on_lineEditSectors_textEdited(const QString &arg1);
    void on_lineEditHeads_textEdited(const QString &arg1);
    void on_lineEditCylinders_textEdited(const QString &arg1);
    void on_lineEditSize_textEdited(const QString &arg1);
    void on_comboBoxBus_currentIndexChanged(int index);
    void on_comboBoxChannel_currentIndexChanged(int index);
    void on_comboBoxFormat_currentIndexChanged(int index);
    void onCreateNewFile();
    void onExistingFileSelected(const QString &fileName, bool precheck);

private:
    Ui::HarddiskDialog *ui;
    bool                existingImageDialog;
    bool                fileReady_ = false;
    bool                sasiBlocked_ = false;
    bool                necCard_ = false; /* The drive models listed are for a NEC PC-98 card. */
    bool                restoreDefaultFormatAfterSasi = false;
    uint32_t            existingSectorSize_ = 512;

    uint32_t cylinders_ = 0;
    uint32_t heads_     = 0;
    uint32_t sectors_   = 0;

    uint32_t max_sectors   = 0;
    uint32_t max_heads     = 0;
    uint32_t max_cylinders = 0;

    bool disallowSizeModifications = false;

    QStringList filters;

    /* The Block Size row holds the VHD block size, the QCOW2 cluster size
       or the allocation of a raw image. */
    QComboBox *comboBoxAllocation = nullptr;
    int        blockSizeKind      = -1;
    void       populateBlockSizes(bool qcow2);
    bool       relinkQcow2Parent(const QByteArray &fileName);

    int  imageFormat() const;
    void setImageFormat(int format);

    bool checkAndAdjustCylinders();
    bool checkAndAdjustHeads();
    bool checkAndAdjustSectors();
    uint32_t sectorSize() const;
    void updateSectorSizeOptions();
    void recalcSize();
    void recalcSelection();
    void refreshSpeeds();
    void updateOkButton();

    SettingsCompleter *scSpeed;
};

#endif // QT_HARDDISKDIALOG_HPP
