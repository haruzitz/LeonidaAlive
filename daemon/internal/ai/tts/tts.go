package tts

import (
	"bytes"
	"encoding/binary"
	"errors"
	"io"
	"net/http"
)

// SynthRequest asks a TTS engine to synthesize text into 24kHz 16-bit mono PCM.
type SynthRequest struct {
	Text        string
	VoiceID     string // Provider voice ID (e.g., "pt-BR-AntonioNeural", "Zephyr", ElevenLabs voice ID)
	StylePrompt string // Gemini/OpenAI style or emotion guidance
	Emotion     string // neutro, alegre, irritado, assustado, desconfiado, apaixonado
	CloneWav    string // Optional path to reference .wav for zero-shot cloners (Chatterbox, F5-TTS, Qwen3-TTS)
}

type SynthResult struct {
	PCM24kMono []byte
	ProviderID string
	VoiceID    string
	LatencyMs  int64
}

type ProviderError struct {
	StatusCode int
	Headers    http.Header
	Message    string
}

func (e *ProviderError) Error() string {
	return e.Message
}

// ParseWAVToPCM24kMono parses a WAV byte slice (16-bit PCM) and resamples linearly to 24000 Hz mono if needed.
func ParseWAVToPCM24kMono(wav []byte) ([]byte, error) {
	if len(wav) < 44 || string(wav[0:4]) != "RIFF" || string(wav[8:12]) != "WAVE" {
		return nil, errors.New("invalid WAV header")
	}
	r := bytes.NewReader(wav[12:])
	var channels uint16 = 1
	var sampleRate uint32 = 24000
	var bitsPerSample uint16 = 16
	var data []byte

	for r.Len() >= 8 {
		var chunkID [4]byte
		var chunkSize uint32
		if _, err := io.ReadFull(r, chunkID[:]); err != nil {
			break
		}
		if err := binary.Read(r, binary.LittleEndian, &chunkSize); err != nil {
			break
		}
		id := string(chunkID[:])
		if int(chunkSize) > r.Len() {
			chunkSize = uint32(r.Len())
		}
		payload := make([]byte, chunkSize)
		if _, err := io.ReadFull(r, payload); err != nil {
			break
		}
		if chunkSize%2 == 1 && r.Len() > 0 {
			_, _ = r.Seek(1, io.SeekCurrent)
		}
		switch id {
		case "fmt ":
			if len(payload) >= 16 {
				channels = binary.LittleEndian.Uint16(payload[2:4])
				sampleRate = binary.LittleEndian.Uint32(payload[4:8])
				bitsPerSample = binary.LittleEndian.Uint16(payload[14:16])
			}
		case "data":
			data = payload
		}
	}
	if len(data) == 0 {
		return nil, errors.New("empty WAV data chunk")
	}
	if bitsPerSample != 16 {
		return nil, errors.New("unsupported WAV bit depth (expected 16-bit PCM)")
	}
	mono := downmixToMono(data, int(channels))
	if sampleRate == 24000 {
		return mono, nil
	}
	return resampleLinear16(mono, int(sampleRate), 24000), nil
}

// WrapPCM24kMonoAsWAV wraps raw 24kHz 16-bit mono PCM into a standard WAV container (used for voice previews).
func WrapPCM24kMonoAsWAV(pcm []byte) []byte {
	var buf bytes.Buffer
	buf.Grow(44 + len(pcm))
	buf.WriteString("RIFF")
	_ = binary.Write(&buf, binary.LittleEndian, uint32(36+len(pcm)))
	buf.WriteString("WAVE")
	buf.WriteString("fmt ")
	_ = binary.Write(&buf, binary.LittleEndian, uint32(16))    // PCM chunk size
	_ = binary.Write(&buf, binary.LittleEndian, uint16(1))     // PCM format
	_ = binary.Write(&buf, binary.LittleEndian, uint16(1))     // Mono
	_ = binary.Write(&buf, binary.LittleEndian, uint32(24000)) // Sample rate
	_ = binary.Write(&buf, binary.LittleEndian, uint32(48000)) // Byte rate
	_ = binary.Write(&buf, binary.LittleEndian, uint16(2))     // Block align
	_ = binary.Write(&buf, binary.LittleEndian, uint16(16))    // Bits per sample
	buf.WriteString("data")
	_ = binary.Write(&buf, binary.LittleEndian, uint32(len(pcm)))
	buf.Write(pcm)
	return buf.Bytes()
}

func downmixToMono(pcm []byte, channels int) []byte {
	if channels <= 1 {
		return pcm
	}
	frameBytes := channels * 2
	frames := len(pcm) / frameBytes
	out := make([]byte, frames*2)
	for i := 0; i < frames; i++ {
		var sum int32
		for c := 0; c < channels; c++ {
			off := i*frameBytes + c*2
			sum += int32(int16(binary.LittleEndian.Uint16(pcm[off : off+2])))
		}
		avg := int16(sum / int32(channels))
		binary.LittleEndian.PutUint16(out[i*2:i*2+2], uint16(avg))
	}
	return out
}

func resampleLinear16(pcm []byte, srcRate, dstRate int) []byte {
	if srcRate <= 0 || srcRate == dstRate || len(pcm) < 4 {
		return pcm
	}
	inSamples := len(pcm) / 2
	outSamples := int(int64(inSamples) * int64(dstRate) / int64(srcRate))
	if outSamples <= 0 {
		return nil
	}
	out := make([]byte, outSamples*2)
	ratio := float64(srcRate) / float64(dstRate)
	for i := 0; i < outSamples; i++ {
		pos := float64(i) * ratio
		idx := int(pos)
		frac := pos - float64(idx)
		if idx >= inSamples-1 {
			idx = inSamples - 1
			frac = 0
		}
		s0 := float64(int16(binary.LittleEndian.Uint16(pcm[idx*2 : idx*2+2])))
		s1 := s0
		if idx+1 < inSamples {
			s1 = float64(int16(binary.LittleEndian.Uint16(pcm[(idx+1)*2 : (idx+1)*2+2])))
		}
		val := int16(s0 + (s1-s0)*frac)
		binary.LittleEndian.PutUint16(out[i*2:i*2+2], uint16(val))
	}
	return out
}
