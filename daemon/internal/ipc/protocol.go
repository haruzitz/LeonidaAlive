package ipc

import (
	"encoding/binary"
	"encoding/json"
	"errors"
	"io"
)

const (
	PipeName           = `\\.\pipe\LeonidaAliveIPC`
	FrameHeaderSize    = 9
	AudioHeaderSize    = 20
	MaxFramePayloadLen = 4 * 1024 * 1024
)

const (
	DaemonVersion   = "1.3.0"
	OpHelloASI      uint8 = 0x01
	OpHelloDaemon   uint8 = 0x02
	OpHeartbeat     uint8 = 0x03
	OpSelfShutdown  uint8 = 0x04
	OpWorldSnapshot uint8 = 0x10
	OpWorldEvent    uint8 = 0x11
	OpPTTStart      uint8 = 0x12
	OpPTTStop       uint8 = 0x13
	OpTextChat      uint8 = 0x14
	OpCancelSpeech  uint8 = 0x15
	OpConfigPatch   uint8 = 0x16
	OpUICommand     uint8 = 0x17
	OpVisionFrame   uint8 = 0x18
	OpHUDStatePush  uint8 = 0x20
	OpSTTResult     uint8 = 0x21
	OpNPCActionCmd  uint8 = 0x22
	OpPhoneSync     uint8 = 0x23
	OpKeyHealthPush uint8 = 0x24
	OpWorldSimPush  uint8 = 0x25
	OpAudioPCMChunk uint8 = 0x80
)

const (
	AudioFlagEOF            uint16 = 1 << 0
	AudioFlagCancelPrevious uint16 = 1 << 1
)

type Frame struct {
	Opcode  uint8
	CorrID  uint32
	Payload []byte
}

func EncodeFrame(opcode uint8, corrID uint32, payload []byte) ([]byte, error) {
	if len(payload) > MaxFramePayloadLen {
		return nil, errors.New("frame payload exceeds 4 MiB")
	}
	buf := make([]byte, FrameHeaderSize+len(payload))
	binary.LittleEndian.PutUint32(buf[0:4], uint32(len(payload)))
	buf[4] = opcode
	binary.LittleEndian.PutUint32(buf[5:9], corrID)
	copy(buf[9:], payload)
	return buf, nil
}

func EncodeJSONFrame(opcode uint8, corrID uint32, v any) ([]byte, error) {
	raw, err := json.Marshal(v)
	if err != nil {
		return nil, err
	}
	return EncodeFrame(opcode, corrID, raw)
}

func DecodeFrame(r io.Reader) (Frame, error) {
	var hdr [FrameHeaderSize]byte
	if _, err := io.ReadFull(r, hdr[:]); err != nil {
		return Frame{}, err
	}
	length := binary.LittleEndian.Uint32(hdr[0:4])
	if length > MaxFramePayloadLen {
		return Frame{}, errors.New("incoming frame exceeds max size")
	}
	payload := make([]byte, length)
	if length > 0 {
		if _, err := io.ReadFull(r, payload); err != nil {
			return Frame{}, err
		}
	}
	return Frame{
		Opcode:  hdr[4],
		CorrID:  binary.LittleEndian.Uint32(hdr[5:9]),
		Payload: payload,
	}, nil
}

func EncodeAudioPCMChunk(speechID, npcHandle, seq, sampleRate uint32, flags, emotionID uint16, pcm []byte) ([]byte, error) {
	payload := make([]byte, AudioHeaderSize+len(pcm))
	binary.LittleEndian.PutUint32(payload[0:4], speechID)
	binary.LittleEndian.PutUint32(payload[4:8], npcHandle)
	binary.LittleEndian.PutUint32(payload[8:12], seq)
	binary.LittleEndian.PutUint32(payload[12:16], sampleRate)
	binary.LittleEndian.PutUint16(payload[16:18], flags)
	binary.LittleEndian.PutUint16(payload[18:20], emotionID)
	copy(payload[20:], pcm)
	return EncodeFrame(OpAudioPCMChunk, speechID, payload)
}

func EmotionToID(mood string) uint16 {
	switch mood {
	case "alegre", "happy":
		return 1
	case "irritado", "angry":
		return 2
	case "assustado", "scared":
		return 3
	case "desconfiado", "suspicious":
		return 4
	case "apaixonado", "romantic":
		return 5
	default:
		return 0
	}
}
