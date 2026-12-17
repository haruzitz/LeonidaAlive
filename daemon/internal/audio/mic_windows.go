//go:build windows

package audio

import (
	"bytes"
	"encoding/binary"
	"errors"
	"fmt"
	"math"
	"sync"
	"syscall"
	"time"
	"unsafe"
)

var (
	winmm                 = syscall.NewLazyDLL("winmm.dll")
	procWaveInGetNumDevs  = winmm.NewProc("waveInGetNumDevs")
	procWaveInGetDevCapsW = winmm.NewProc("waveInGetDevCapsW")
	procWaveInOpen        = winmm.NewProc("waveInOpen")
	procWaveInClose       = winmm.NewProc("waveInClose")
	procWaveInPrepareHdr  = winmm.NewProc("waveInPrepareHeader")
	procWaveInUnprepare   = winmm.NewProc("waveInUnprepareHeader")
	procWaveInAddBuffer   = winmm.NewProc("waveInAddBuffer")
	procWaveInStart       = winmm.NewProc("waveInStart")
	procWaveInStop        = winmm.NewProc("waveInStop")
	procWaveInReset       = winmm.NewProc("waveInReset")
)

const (
	waveMapper = 0xFFFFFFFF
	whdrDone   = 0x00000001
	sampleRate = 16000
)

type waveFormatEx struct {
	wFormatTag      uint16
	nChannels       uint16
	nSamplesPerSec  uint32
	nAvgBytesPerSec uint32
	nBlockAlign     uint16
	wBitsPerSample  uint16
	cbSize          uint16
}

type waveHdr struct {
	lpData          uintptr
	dwBufferLength  uint32
	dwBytesRecorded uint32
	dwUser          uintptr
	dwFlags         uint32
	dwLoops         uint32
	lpNext          uintptr
	reserved        uintptr
}

type waveInCapsW struct {
	wMid           uint16
	wPid           uint16
	vDriverVersion uint32
	szPname        [32]uint16
	dwFormats      uint32
	wChannels      uint16
	wReserved1     uint16
}

type MicDevice struct {
	ID   int    `json:"id"`
	Name string `json:"name"`
}

// ListMicrophones enumerates available Windows recording devices via winmm.dll.
func ListMicrophones() []MicDevice {
	count, _, _ := procWaveInGetNumDevs.Call()
	out := []MicDevice{{ID: -1, Name: "Padrão do Windows (WaveMapper)"}}
	for i := 0; i < int(count); i++ {
		var caps waveInCapsW
		r, _, _ := procWaveInGetDevCapsW.Call(uintptr(i), uintptr(unsafe.Pointer(&caps)), unsafe.Sizeof(caps))
		if r == 0 {
			name := syscall.UTF16ToString(caps.szPname[:])
			out = append(out, MicDevice{ID: i, Name: name})
		}
	}
	return out
}

// MicRecorder captures 16kHz 16-bit mono PCM from Windows waveIn and streams live VU meter RMS levels.
type MicRecorder struct {
	mu        sync.Mutex
	recording bool
	stopCh    chan struct{}
	doneCh    chan struct{}
	pcmBuf    bytes.Buffer
	lastRMS   float64
	startTime time.Time
}

func NewMicRecorder() *MicRecorder {
	return &MicRecorder{}
}

func (m *MicRecorder) Start(deviceID int, onLevel func(rms float64, durationSec float64)) error {
	m.mu.Lock()
	if m.recording {
		m.mu.Unlock()
		return errors.New("já gravando")
	}
	m.pcmBuf.Reset()
	m.lastRMS = 0
	m.startTime = time.Now()
	m.stopCh = make(chan struct{})
	m.doneCh = make(chan struct{})

	dev := uintptr(waveMapper)
	if deviceID >= 0 {
		dev = uintptr(deviceID)
	}
	wfx := waveFormatEx{
		wFormatTag:      1, // WAVE_FORMAT_PCM
		nChannels:       1,
		nSamplesPerSec:  sampleRate,
		nAvgBytesPerSec: sampleRate * 2,
		nBlockAlign:     2,
		wBitsPerSample:  16,
	}
	var hWaveIn uintptr
	r, _, _ := procWaveInOpen.Call(
		uintptr(unsafe.Pointer(&hWaveIn)),
		dev,
		uintptr(unsafe.Pointer(&wfx)),
		0, 0, 0, // CALLBACK_NULL
	)
	if r != 0 {
		m.mu.Unlock()
		return fmt.Errorf("waveInOpen falhou (código %d)", r)
	}

	const numBufs = 4
	const bufSamples = 480 // 30ms @ 16kHz
	const bufBytes = bufSamples * 2
	rawStorage := make([][]byte, numBufs)
	hdrs := make([]waveHdr, numBufs)
	for i := 0; i < numBufs; i++ {
		rawStorage[i] = make([]byte, bufBytes)
		hdrs[i] = waveHdr{
			lpData:         uintptr(unsafe.Pointer(&rawStorage[i][0])),
			dwBufferLength: bufBytes,
		}
		procWaveInPrepareHdr.Call(hWaveIn, uintptr(unsafe.Pointer(&hdrs[i])), unsafe.Sizeof(hdrs[i]))
		procWaveInAddBuffer.Call(hWaveIn, uintptr(unsafe.Pointer(&hdrs[i])), unsafe.Sizeof(hdrs[i]))
	}

	if r, _, _ := procWaveInStart.Call(hWaveIn); r != 0 {
		procWaveInReset.Call(hWaveIn)
		procWaveInClose.Call(hWaveIn)
		m.mu.Unlock()
		return fmt.Errorf("waveInStart falhou (código %d)", r)
	}

	m.recording = true
	stopCh := m.stopCh
	doneCh := m.doneCh
	m.mu.Unlock()

	go func() {
		defer close(doneCh)
		ticker := time.NewTicker(15 * time.Millisecond)
		defer ticker.Stop()

		for {
			select {
			case <-stopCh:
				procWaveInStop.Call(hWaveIn)
				procWaveInReset.Call(hWaveIn)
				for i := 0; i < numBufs; i++ {
					if hdrs[i].dwBytesRecorded > 0 {
						n := int(hdrs[i].dwBytesRecorded)
						if n > len(rawStorage[i]) {
							n = len(rawStorage[i])
						}
						m.mu.Lock()
						m.pcmBuf.Write(rawStorage[i][:n])
						m.mu.Unlock()
					}
					procWaveInUnprepare.Call(hWaveIn, uintptr(unsafe.Pointer(&hdrs[i])), unsafe.Sizeof(hdrs[i]))
				}
				procWaveInClose.Call(hWaveIn)
				return
			case <-ticker.C:
				for i := 0; i < numBufs; i++ {
					if (hdrs[i].dwFlags & whdrDone) != 0 {
						n := int(hdrs[i].dwBytesRecorded)
						if n > 0 && n <= len(rawStorage[i]) {
							chunk := rawStorage[i][:n]
							rms := computeRMS(chunk)
							m.mu.Lock()
							m.pcmBuf.Write(chunk)
							m.lastRMS = rms
							dur := time.Since(m.startTime).Seconds()
							m.mu.Unlock()
							if onLevel != nil {
								onLevel(rms, dur)
							}
						}
						hdrs[i].dwFlags &^= whdrDone
						hdrs[i].dwBytesRecorded = 0
						procWaveInAddBuffer.Call(hWaveIn, uintptr(unsafe.Pointer(&hdrs[i])), unsafe.Sizeof(hdrs[i]))
					}
				}
			}
		}
	}()

	return nil
}

// Stop stops recording, applies lightweight VAD edge trimming, and returns a 16kHz mono WAV buffer.
func (m *MicRecorder) Stop() ([]byte, float64, error) {
	m.mu.Lock()
	if !m.recording {
		m.mu.Unlock()
		return nil, 0, errors.New("não estava gravando")
	}
	m.recording = false
	close(m.stopCh)
	doneCh := m.doneCh
	dur := time.Since(m.startTime).Seconds()
	m.mu.Unlock()

	<-doneCh

	m.mu.Lock()
	raw := append([]byte(nil), m.pcmBuf.Bytes()...)
	m.mu.Unlock()

	trimmed := trimSilence16k(raw, 260)
	if len(trimmed) < 1600 {
		trimmed = raw
	}
	return WrapPCM16kMonoAsWAV(trimmed), dur, nil
}

func (m *MicRecorder) IsRecording() bool {
	m.mu.Lock()
	defer m.mu.Unlock()
	return m.recording
}

// WrapPCM16kMonoAsWAV wraps 16kHz 16-bit mono PCM into a WAV container for Whisper STT.
func WrapPCM16kMonoAsWAV(pcm []byte) []byte {
	var buf bytes.Buffer
	buf.Grow(44 + len(pcm))
	buf.WriteString("RIFF")
	_ = binary.Write(&buf, binary.LittleEndian, uint32(36+len(pcm)))
	buf.WriteString("WAVE")
	buf.WriteString("fmt ")
	_ = binary.Write(&buf, binary.LittleEndian, uint32(16))
	_ = binary.Write(&buf, binary.LittleEndian, uint16(1))
	_ = binary.Write(&buf, binary.LittleEndian, uint16(1))
	_ = binary.Write(&buf, binary.LittleEndian, uint32(sampleRate))
	_ = binary.Write(&buf, binary.LittleEndian, uint32(sampleRate*2))
	_ = binary.Write(&buf, binary.LittleEndian, uint16(2))
	_ = binary.Write(&buf, binary.LittleEndian, uint16(16))
	buf.WriteString("data")
	_ = binary.Write(&buf, binary.LittleEndian, uint32(len(pcm)))
	buf.Write(pcm)
	return buf.Bytes()
}

func computeRMS(pcm []byte) float64 {
	if len(pcm) < 2 {
		return 0
	}
	n := len(pcm) / 2
	var sum float64
	for i := 0; i < n; i++ {
		s := float64(int16(binary.LittleEndian.Uint16(pcm[i*2:i*2+2]))) / 32768.0
		sum += s * s
	}
	rms := math.Sqrt(sum / float64(n))
	// Boost gently for readable HUD VU bar (0..1)
	scaled := rms * 4.5
	if scaled > 1.0 {
		scaled = 1.0
	}
	return scaled
}

func trimSilence16k(pcm []byte, threshold int16) []byte {
	if len(pcm) < 3200 {
		return pcm
	}
	samples := len(pcm) / 2
	start := 0
	for start < samples {
		v := int16(binary.LittleEndian.Uint16(pcm[start*2 : start*2+2]))
		if v > threshold || v < -threshold {
			break
		}
		start++
	}
	end := samples - 1
	for end > start {
		v := int16(binary.LittleEndian.Uint16(pcm[end*2 : end*2+2]))
		if v > threshold || v < -threshold {
			break
		}
		end--
	}
	// Keep 150ms padding around speech
	pad := 2400
	start -= pad
	if start < 0 {
		start = 0
	}
	end += pad
	if end >= samples {
		end = samples - 1
	}
	if end <= start {
		return pcm
	}
	return pcm[start*2 : (end+1)*2]
}
