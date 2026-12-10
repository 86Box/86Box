#ifndef QT_PREFERENCESSOUND_HPP
#define QT_PREFERENCESSOUND_HPP

#include <QWidget>

namespace Ui {
class PreferencesSound;
}

/* The audio output device and resampler, shared by the emulator and the VM
   manager. */
class PreferencesSound : public QWidget {
    Q_OBJECT

public:
    explicit PreferencesSound(QWidget *parent = nullptr);
    ~PreferencesSound();

    void save();

private:
    void populateAudioOutputDevices();
    void populateResamplers();

    Ui::PreferencesSound *ui;
};

#endif // QT_PREFERENCESSOUND_HPP
