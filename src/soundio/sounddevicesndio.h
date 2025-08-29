#pragma once

#include <sndio.h>

#ifdef __LINUX__
#include <pthread.h>
#endif

#include <QString>
#include <QThread>
#include <atomic>
#include <memory>

#include "control/pollingcontrolproxy.h"
#include "soundio/sounddevice.h"
#include "soundio/soundmanagerconfig.h"
#include "util/duration.h"
#include "util/fifo.h"
#include "util/performancetimer.h"

class SoundManager;
class SoundDeviceSndioThread;

class SoundDeviceSndio : public SoundDevice {
  public:
    SoundDeviceSndio(UserSettingsPointer config,
            SoundManager* sm,
            const QString& deviceName,
            unsigned int devIndex);
    ~SoundDeviceSndio() override;

    SoundDeviceStatus open(bool isClkRefDevice, int syncBuffers) override;
    bool isOpen() const override;
    SoundDeviceStatus close() override;
    void readProcess(SINT framesPerBuffer) override;
    void writeProcess(SINT framesPerBuffer) override;
    QString getError() const override;

    mixxx::audio::SampleRate getDefaultSampleRate() const override {
        return SoundManagerConfig::kMixxxDefaultSampleRate;
    }

    // Method called by the audio thread for clock reference devices
    void callbackProcessClkRef();

  private:
    void updateAudioLatencyUsage(const SINT framesPerBuffer);
    void closeHandles(); // Close sndio handles without resetting device state

    // sndio handles for playback and recording
    struct sio_hdl* m_playHandle;
    struct sio_hdl* m_recHandle;
    
    // sndio parameters
    struct sio_par m_par;
    
    // Device identification
    QString m_deviceName;  // e.g., "snd/0", "snd/1"
    unsigned int m_deviceIndex;
    
    // State tracking
    bool m_isOpen;
    QString m_lastError;
    
    // Buffer management
    std::unique_ptr<FIFO<CSAMPLE>> m_outputFifo;
    std::unique_ptr<FIFO<CSAMPLE>> m_inputFifo;
    
    // Audio format conversion buffers
    std::vector<int16_t> m_outputBuffer16;
    std::vector<int16_t> m_inputBuffer16;
    
    // Performance monitoring
    PollingControlProxy m_audioLatencyUsage;
    mixxx::Duration m_timeInAudioCallback;
    int m_framesSinceAudioLatencyUsageUpdate;
    int m_syncBuffers;
    PerformanceTimer m_clkRefTimer;
    
    // Audio processing thread for clock reference device
    std::unique_ptr<SoundDeviceSndioThread> m_pThread;
    bool m_isClkRefDevice;
    qint64 m_targetTime;
};

class SoundDeviceSndioThread : public QThread {
    Q_OBJECT
  public:
    SoundDeviceSndioThread(SoundDeviceSndio* pParent)
        : m_pParent(pParent),
          m_stop(false) {
    }

    void stop() {
        m_stop = true;
    }

  private:
    void run() override {
#ifdef __LINUX__
        struct sched_param spm = { 0 };
        spm.sched_priority = 1;
        if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &spm)) {
            qWarning() << "SoundDeviceSndioThread: Failed bumping priority";
        }
#endif

        while(!m_stop) {
            m_pParent->callbackProcessClkRef();
        }
    }
    SoundDeviceSndio* m_pParent;
    bool m_stop;
};