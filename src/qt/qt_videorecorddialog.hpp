/* SPDX-License-Identifier: GPL-2.0-or-later
 * Video recording dialog (Tools menu).
 */
#ifndef QT_VIDEORECORDDIALOG_HPP
#define QT_VIDEORECORDDIALOG_HPP

#include <QDialog>

extern "C" {
#include <86box/video_record.h>
}

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QFormLayout;
class QGroupBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QTabWidget;
class QTimer;

/* Not modal, and kept while the emulator runs: it also looks after a running
   recording while it is closed. */
class VideoRecordDialog : public QDialog {
    Q_OBJECT

public:
    explicit VideoRecordDialog(QWidget *parent = nullptr);

    static QString folder();

public slots:
    void stop();

signals:
    void recordingChanged(bool recording);

protected:
    void showEvent(QShowEvent *event) override;

private:
    QWidget *createPictureTab();
    QWidget *createVideoTab();
    QWidget *createSoundTab();

    void                  load();
    void                  save() const;
    video_record_params_t params() const;

    void start();
    void poll();
    void browse();
    void updateMonitors();
    void updateWidgets();
    void updateSource();
    void updatePreview();
    void newFileName();
    void setSuffix(const QString &suffix);
    bool useFfmpeg() const;
    bool useRenderer() const;
    bool allMonitors() const;

    static QString defaultFolder();
    static QString errorText(const video_record_status_t &status);

    QComboBox      *formatBox;
    QLineEdit      *fileEdit;
    QPushButton    *browseButton;
    QComboBox      *monitorBox;
    QComboBox      *sourceBox;
    QTabWidget     *tabs;

    QComboBox      *sizeBox;
    QSpinBox       *widthBox;
    QSpinBox       *heightBox;
    QCheckBox      *shrinkBox;
    QComboBox      *aspectBox;
    QSpinBox       *aspectXBox;
    QSpinBox       *aspectYBox;
    QComboBox      *fitBox;
    QComboBox      *filterBox;
    QLabel         *inputLabel;
    QLabel         *previewLabel;

    QComboBox      *rateBox;
    QDoubleSpinBox *fpsBox;
    QComboBox      *chromaBox;
    QComboBox      *behindBox;
    QGroupBox      *webmGroup;
    QComboBox      *codecBox;
    QComboBox      *controlBox;
    QSpinBox       *quantizerBox;
    QSpinBox       *bitrateBox;
    QSpinBox       *speedBox;
    QSpinBox       *threadsBox;
    QSpinBox       *keyframeBox;
    QGroupBox      *ffmpegGroup;
    QComboBox      *presetBox;
    QPlainTextEdit *argsEdit;
    QLabel         *commandLabel;

    QCheckBox      *soundBox;
    QCheckBox      *volumeBox;
    QSpinBox       *soundBitrateBox;
    QLabel         *soundBitrateLabel;

    QLabel         *statusLabel;
    QPushButton    *startButton;
    QPushButton    *stopButton;

    QTimer         *timer;
    QString         ffmpegSuffix;
    QStringList     activeFiles;
    bool            activeAllMonitors = false;
    bool            customPath        = false;
    bool            recording         = false;
};

#endif /* QT_VIDEORECORDDIALOG_HPP */
