#include "soundio/sounddevicesndio.h"

#include <unistd.h>
#include <QtDebug>

#include "control/controlobject.h"
#include "soundio/soundmanager.h"
#include "soundio/soundmanagerutil.h"
#include "util/defs.h"
#include "util/math.h"
#include "util/sample.h"
#include "util/timer.h"
#include "util/trace.h"

#define MIXXX_SNDIO_STRING "sndio"

// Comprehensive debug logging for sndio troubleshooting
#define SNDIO_DEBUG 1
#ifdef SNDIO_DEBUG
#define SNDIO_LOG(msg) qDebug() << "SNDIO:" << __FUNCTION__ << ":" << __LINE__ << msg
#else  
#define SNDIO_LOG(msg)
#endif

namespace {

constexpr int kCpuUsageUpdateRate = 30; // in 1/s, fits to display frame rate

} // anonymous namespace

SoundDeviceSndio::SoundDeviceSndio(UserSettingsPointer config,
        SoundManager* sm,
        const QString& deviceName,
        unsigned int devIndex)
        : SoundDevice(config, sm),
          m_playHandle(nullptr),
          m_recHandle(nullptr),
          m_deviceName(deviceName),
          m_deviceIndex(devIndex),
          m_isOpen(false),
          m_audioLatencyUsage(QStringLiteral("[App]"), QStringLiteral("audio_latency_usage")),
          m_framesSinceAudioLatencyUsageUpdate(0),
          m_syncBuffers(2),
          m_isClkRefDevice(false),
          m_targetTime(0) {
    // Setting parent class members:
    m_hostAPI = MIXXX_SNDIO_STRING;
    m_sampleRate = SoundManagerConfig::kMixxxDefaultSampleRate;
    m_deviceId.name = deviceName;
    m_deviceId.sndioDeviceIndex = devIndex;
    m_strDisplayName = deviceName;
    
    // Initialize sndio parameters to defaults
    sio_initpar(&m_par);
    
    // Probe device capabilities to determine channels
    // We'll do this properly in open(), for now set reasonable defaults
    m_numInputChannels = mixxx::audio::ChannelCount(2);  // Assume stereo
    m_numOutputChannels = mixxx::audio::ChannelCount(2); // Assume stereo
}

SoundDeviceSndio::~SoundDeviceSndio() {
    close();
}

SoundDeviceStatus SoundDeviceSndio::open(bool isClkRefDevice, int syncBuffers) {
    qDebug() << "SNDIO DEBUG: Opening device" << m_deviceId.name << "isClkRef:" << isClkRefDevice << "syncBuffers:" << syncBuffers;
    qDebug() << "SoundDeviceSndio::open()" << m_deviceId;
    
    m_isClkRefDevice = isClkRefDevice;
    qDebug() << "SNDIO DEBUG: m_isClkRefDevice set to:" << m_isClkRefDevice;

    if (m_audioOutputs.empty() && m_audioInputs.empty()) {
        m_lastError = QStringLiteral(
                "No inputs or outputs in SoundDeviceSndio::open() "
                "(THIS IS A BUG, this should be filtered by SM::setupDevices)");
        return SoundDeviceStatus::Error;
    }

    // Close any existing handles without resetting m_isClkRefDevice
    closeHandles();

    // Setup sndio parameters
    sio_initpar(&m_par);
    m_par.bits = 16;           // 16-bit samples
    m_par.bps = SIO_BPS(16);   // 2 bytes per sample
    m_par.sig = 1;             // signed
    m_par.le = SIO_LE_NATIVE;  // native endianness
    m_par.msb = 1;             // MSB aligned
    m_par.rate = static_cast<unsigned int>(m_sampleRate.toDouble());
    
    // Determine required channels for outputs
    int outputChannels = 0;
    if (!m_audioOutputs.empty()) {
        for (const AudioOutput& out : m_audioOutputs) {
            ChannelGroup channelGroup = out.getChannelGroup();
            int highChannel = channelGroup.getChannelBase() + channelGroup.getChannelCount();
            if (outputChannels < highChannel) {
                outputChannels = highChannel;
            }
        }
        m_par.pchan = outputChannels;
    } else {
        m_par.pchan = 0;
    }

    // Determine required channels for inputs
    int inputChannels = 0;
    if (!m_audioInputs.empty()) {
        for (const AudioInput& in : m_audioInputs) {
            ChannelGroup channelGroup = in.getChannelGroup();
            int highChannel = channelGroup.getChannelBase() + channelGroup.getChannelCount();
            if (inputChannels < highChannel) {
                inputChannels = highChannel;
            }
        }
        m_par.rchan = inputChannels;
    } else {
        m_par.rchan = 0;
    }

    // Set buffer size based on configured frames per buffer
    SINT framesPerBuffer = m_configFramesPerBuffer;
    if (framesPerBuffer <= 0) {
        framesPerBuffer = 1024; // Default buffer size
    }
    
    // Set sndio buffer parameters
    m_par.appbufsz = framesPerBuffer * 2; // Double buffer for safety
    m_par.round = framesPerBuffer;
    
    double bufferMSec = framesPerBuffer / m_sampleRate.toDouble() * 1000;
    qDebug() << "Requested sample rate: " << m_sampleRate << "Hz and buffer size:"
             << bufferMSec << "ms";
    qDebug() << "Output channels:" << m_par.pchan << "| Input channels:" << m_par.rchan;

    // Open sndio devices
    unsigned int mode = 0;
    if (m_par.pchan > 0) {
        mode |= SIO_PLAY;
    }
    if (m_par.rchan > 0) {
        mode |= SIO_REC;
    }

    if (mode == 0) {
        m_lastError = QStringLiteral("No input or output channels requested");
        return SoundDeviceStatus::Error;
    }

    // Try to open the sndio device
    QString devicePath = m_deviceName;
    struct sio_hdl* handle;
    
    // Handle default device specially - use SIO_DEVANY
    if (m_deviceName == "default") {
        handle = sio_open(SIO_DEVANY, mode, 0);
    } else {
        handle = sio_open(devicePath.toLocal8Bit().constData(), mode, 0);
    }
    
    if (!handle) {
        m_lastError = QStringLiteral("Failed to open sndio device: %1").arg(devicePath);
        return SoundDeviceStatus::Error;
    }

    // Set parameters
    if (!sio_setpar(handle, &m_par)) {
        m_lastError = QStringLiteral("Failed to set sndio parameters");
        sio_close(handle);
        return SoundDeviceStatus::Error;
    }

    // Get actual parameters negotiated by sndio
    if (!sio_getpar(handle, &m_par)) {
        m_lastError = QStringLiteral("Failed to get sndio parameters");
        sio_close(handle);
        return SoundDeviceStatus::Error;
    }

    qDebug() << "Negotiated sndio parameters:";
    qDebug() << "  Sample rate:" << m_par.rate;
    qDebug() << "  Bits per sample:" << m_par.bits;
    qDebug() << "  Output channels:" << m_par.pchan;
    qDebug() << "  Input channels:" << m_par.rchan;
    qDebug() << "  Buffer size:" << m_par.bufsz;
    qDebug() << "  Round size:" << m_par.round;

    // Update our sample rate to match what sndio negotiated
    m_sampleRate = mixxx::audio::SampleRate::fromDouble(m_par.rate);

    // Store the handle(s)
    if (mode & SIO_PLAY) {
        m_playHandle = handle;
    }
    if (mode & SIO_REC) {
        m_recHandle = handle;
    }

    // Initialize conversion buffers
    int maxFrames = m_par.round > 0 ? m_par.round : framesPerBuffer;
    if (m_par.pchan > 0) {
        m_outputBuffer16.resize(maxFrames * m_par.pchan);
    }
    if (m_par.rchan > 0) {
        m_inputBuffer16.resize(maxFrames * m_par.rchan);
    }

    // Start the stream
    if (!sio_start(handle)) {
        m_lastError = QStringLiteral("Failed to start sndio stream");
        sio_close(handle);
        m_playHandle = nullptr;
        m_recHandle = nullptr;
        return SoundDeviceStatus::Error;
    }

    m_isOpen = true;
    m_lastError.clear();
    m_syncBuffers = syncBuffers;

    // Create audio thread for clock reference device
    qDebug() << "SNDIO DEBUG: Checking m_isClkRefDevice:" << m_isClkRefDevice;
    if (m_isClkRefDevice) {
        qDebug() << "SNDIO DEBUG: Creating sndio audio thread for clock reference device";
        
        // Calculate buffer time for control objects
        SINT framesPerBuffer = m_par.round > 0 ? m_par.round : m_configFramesPerBuffer;
        const auto bufferTime = mixxx::Duration::fromSeconds(
                framesPerBuffer / m_sampleRate.toDouble());
        
        // Update control objects for engine synchronization
        ControlObject::set(ConfigKey("[App]", "output_latency_ms"), bufferTime.toDoubleMillis());
        ControlObject::set(ConfigKey("[App]", "samplerate"), m_sampleRate);
        
        // Initialize timing
        m_targetTime = 0;
        m_clkRefTimer.start();
        
        // Create and start the audio processing thread
        m_pThread = std::make_unique<SoundDeviceSndioThread>(this);
        m_pThread->start();
        
        qDebug() << "Audio thread started for" << m_deviceName;
    }

    SNDIO_LOG("*** DEVICE OPENED SUCCESSFULLY ***");
    SNDIO_LOG("Device:" << m_deviceName << "Sample rate:" << m_par.rate << "Channels out/in:" << m_par.pchan << "/" << m_par.rchan);
    SNDIO_LOG("playHandle:" << (m_playHandle ? "VALID" : "NULL") << "recHandle:" << (m_recHandle ? "VALID" : "NULL"));
    qDebug() << "SoundDeviceSndio::open() successful";
    return SoundDeviceStatus::Ok;
}

bool SoundDeviceSndio::isOpen() const {
    return m_isOpen;
}

void SoundDeviceSndio::closeHandles() {
    // Stop and close sndio handles only, without resetting device state
    if (m_playHandle) {
        sio_stop(m_playHandle);
        sio_close(m_playHandle);
        m_playHandle = nullptr;
    }
    
    if (m_recHandle && m_recHandle != m_playHandle) {
        sio_stop(m_recHandle);
        sio_close(m_recHandle);
        m_recHandle = nullptr;
    }
    
    // Clear buffers but don't reset other state variables
    m_outputBuffer16.clear();
    m_inputBuffer16.clear();
}

SoundDeviceStatus SoundDeviceSndio::close() {
    qDebug() << "SoundDeviceSndio::close()" << m_deviceId;

    // Stop the audio thread first
    if (m_pThread) {
        qDebug() << "Stopping sndio audio thread for" << m_deviceName;
        m_pThread->stop();
        m_pThread->wait(5000); // Wait up to 5 seconds for thread to finish
        m_pThread.reset();
        qDebug() << "Audio thread stopped for" << m_deviceName;
    }

    // Close sndio handles
    closeHandles();

    // Reset device state
    m_isOpen = false;
    m_isClkRefDevice = false;
    m_targetTime = 0;
    
    return SoundDeviceStatus::Ok;
}

void SoundDeviceSndio::readProcess(SINT framesPerBuffer) {
    // This method is called by SoundManager but only do I/O if device is actually open and active
    if (!m_isOpen || !m_recHandle || m_audioInputs.empty()) {
        return;
    }

    // Calculate buffer sizes
    int inChunkSize = framesPerBuffer * m_par.rchan;
    if (m_inputBuffer16.size() < static_cast<size_t>(inChunkSize)) {
        m_inputBuffer16.resize(inChunkSize);
    }
    
    size_t bytesToRead = inChunkSize * sizeof(int16_t);
    size_t bytesRead = sio_read(m_recHandle, m_inputBuffer16.data(), bytesToRead);
    
    if (bytesRead > 0) {
        int actualFrames = bytesRead / (m_par.rchan * sizeof(int16_t));
        
        // Convert and compose input buffer
        std::vector<CSAMPLE> convertedBuffer(inChunkSize);
        for (int i = 0; i < static_cast<int>(bytesRead / sizeof(int16_t)); ++i) {
            convertedBuffer[i] = static_cast<CSAMPLE>(m_inputBuffer16[i]) / 32768.0f;
        }
        
        composeInputBuffer(convertedBuffer.data(), actualFrames, 0, m_par.rchan);
    }
}

void SoundDeviceSndio::writeProcess(SINT framesPerBuffer) {
    // This method is called by SoundManager but only do I/O if device is actually open and active
    if (!m_isOpen || !m_playHandle || m_audioOutputs.empty()) {
        return;
    }

    // Calculate buffer sizes
    int outChunkSize = framesPerBuffer * m_par.pchan;
    if (m_outputBuffer16.size() < static_cast<size_t>(outChunkSize)) {
        m_outputBuffer16.resize(outChunkSize);
    }
    
    // Compose output buffer from Mixxx audio engine
    std::vector<CSAMPLE> outputBuffer(outChunkSize);
    composeOutputBuffer(outputBuffer.data(), framesPerBuffer, 0, m_par.pchan);
    
    // Convert from CSAMPLE to int16_t
    for (int i = 0; i < outChunkSize; ++i) {
        m_outputBuffer16[i] = static_cast<int16_t>(outputBuffer[i] * 32767.0f);
    }

    // Write to sndio
    size_t bytesToWrite = outChunkSize * sizeof(int16_t);
    size_t bytesWritten = sio_write(m_playHandle, m_outputBuffer16.data(), bytesToWrite);
    
    if (bytesWritten != bytesToWrite) {
        m_pSoundManager->underflowHappened(10);
    }
}

void SoundDeviceSndio::callbackProcessClkRef() {
    Trace trace("SoundDeviceSndio::callbackProcessClkRef");
    
    if (!m_isOpen) {
        return;
    }
    
    // Calculate buffer size based on sndio parameters
    SINT framesPerBuffer = m_par.round > 0 ? m_par.round : m_configFramesPerBuffer;
    if (framesPerBuffer <= 0) {
        framesPerBuffer = 1024; // fallback
    }
    
    // This is the correct pattern from Network device:
    // Call SoundManager methods, which will then call our readProcess/writeProcess
    
    m_pSoundManager->readProcess(framesPerBuffer);

    {
        ScopedTimer t(QStringLiteral("SoundDeviceSndio::callbackProcessClkRef prepare %1"),
                m_deviceId.debugName());
        m_pSoundManager->onDeviceOutputCallback(framesPerBuffer);
    }

    m_pSoundManager->writeProcess(framesPerBuffer);

    // Calculate timing for proper audio scheduling
    const auto bufferTime = mixxx::Duration::fromSeconds(
            framesPerBuffer / m_sampleRate.toDouble());
    const qint64 bufferTimeMicros = bufferTime.toIntegerMicros();
    
    // Initialize target time on first call
    if (m_targetTime == 0) {
        m_targetTime = m_clkRefTimer.elapsed().toIntegerMicros() + bufferTimeMicros;
    }
    
    // Update target time for next callback
    m_targetTime += bufferTimeMicros;
    
    // Sleep until next callback time to maintain proper timing
    qint64 currentTime = m_clkRefTimer.elapsed().toIntegerMicros();
    if (m_targetTime > currentTime) {
        qint64 sleepTime = m_targetTime - currentTime;
        if (sleepTime > 0 && sleepTime < bufferTimeMicros * 2) {
            // Sleep for the remaining time (in microseconds)
            usleep(static_cast<unsigned long>(sleepTime));
        }
    } else if (currentTime - m_targetTime > bufferTimeMicros) {
        // We're running late, reset timing to avoid drift
        m_targetTime = currentTime;
    }
}

QString SoundDeviceSndio::getError() const {
    return m_lastError;
}

void SoundDeviceSndio::updateAudioLatencyUsage(const SINT framesPerBuffer) {
    m_framesSinceAudioLatencyUsageUpdate += framesPerBuffer;
    if (m_framesSinceAudioLatencyUsageUpdate > m_sampleRate.toDouble() / kCpuUsageUpdateRate) {
        double msInAudioCallback = m_timeInAudioCallback.toDoubleMillis();
        double framesPerSecond = m_framesSinceAudioLatencyUsageUpdate;
        double msPerSecond = framesPerSecond / m_sampleRate.toDouble() * 1000;
        double audioLatencyUsage = msInAudioCallback / msPerSecond;
        m_audioLatencyUsage.set(audioLatencyUsage);
        m_framesSinceAudioLatencyUsageUpdate = 0;
    }
}

#include "moc_sounddevicesndio.cpp"