package tts

import (
	"bytes"
	"context"
	"crypto/rand"
	"crypto/sha256"
	"encoding/hex"
	"errors"
	"fmt"
	"html"
	"net/http"
	"strings"
	"time"

	"github.com/gorilla/websocket"
)

const (
	edgeTrustedToken = "6A5AA1D4EAFF4E9FB37E23D68491D6F4"
	edgeWSSBase      = "wss://speech.platform.bing.com/consumer/speech/synthesize/readaloud/edge/v1"
)

// EdgeNeuralClient connects directly to Microsoft's neural cloud TTS WebSocket (zero Windows SAPI).
// Requests raw-24khz-16bit-mono-pcm so playback is immediate without MP3 decoding.
type EdgeNeuralClient struct {
	dialer *websocket.Dialer
}

func NewEdgeNeuralClient() *EdgeNeuralClient {
	return &EdgeNeuralClient{
		dialer: &websocket.Dialer{
			HandshakeTimeout: 8 * time.Second,
		},
	}
}

func (c *EdgeNeuralClient) Synthesize(ctx context.Context, req SynthRequest) ([]byte, error) {
	voice := req.VoiceID
	if voice == "" {
		voice = "pt-BR-AntonioNeural"
	}
	connID := newHexUUID()
	secGEC := generateSecMSGEC()
	url := fmt.Sprintf("%s?TrustedClientToken=%s&Sec-MS-GEC=%s&Sec-MS-GEC-Version=1-130.0.2849.68&ConnectionId=%s",
		edgeWSSBase, edgeTrustedToken, secGEC, connID)

	hdr := http.Header{}
	hdr.Set("Origin", "chrome-extension://jdiccldimpdaibmpdkjnbmckianbfold")
	hdr.Set("User-Agent", "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/130.0.0.0 Safari/537.36 Edg/130.0.0.0")

	conn, _, err := c.dialer.DialContext(ctx, url, hdr)
	if err != nil {
		return nil, &ProviderError{StatusCode: 0, Message: "edge tts dial: " + err.Error()}
	}
	defer conn.Close()

	ts := time.Now().UTC().Format("Mon Jan 02 2006 15:04:05 GMT+0000 (Coordinated Universal Time)")
	configMsg := fmt.Sprintf(
		"X-Timestamp:%s\r\nContent-Type:application/json; charset=utf-8\r\nPath:speech.config\r\n\r\n"+
			`{"context":{"synthesis":{"audio":{"metadataoptions":{"sentenceBoundaryEnabled":"false","wordBoundaryEnabled":"false"},"outputFormat":"raw-24khz-16bit-mono-pcm"}}}}`,
		ts,
	)
	if err := conn.WriteMessage(websocket.TextMessage, []byte(configMsg)); err != nil {
		return nil, err
	}

	lang := "pt-BR"
	if strings.HasPrefix(voice, "en-") {
		lang = "en-US"
	}
	ssml := fmt.Sprintf(
		`<speak version='1.0' xmlns='http://www.w3.org/2001/10/synthesis' xml:lang='%s'><voice name='%s'><prosody pitch='+0Hz' rate='+0%%'>%s</prosody></voice></speak>`,
		lang, voice, html.EscapeString(req.Text),
	)
	reqID := newHexUUID()
	ssmlMsg := fmt.Sprintf(
		"X-RequestId:%s\r\nContent-Type:application/ssml+xml\r\nX-Timestamp:%sZ\r\nPath:ssml\r\n\r\n%s",
		reqID, time.Now().UTC().Format("2006-01-02T15:04:05.000"), ssml,
	)
	if err := conn.WriteMessage(websocket.TextMessage, []byte(ssmlMsg)); err != nil {
		return nil, err
	}

	var pcmOut bytes.Buffer
	for {
		if ctx.Err() != nil {
			return nil, ctx.Err()
		}
		_ = conn.SetReadDeadline(time.Now().Add(15 * time.Second))
		msgType, data, err := conn.ReadMessage()
		if err != nil {
			if pcmOut.Len() > 0 {
				break
			}
			return nil, err
		}
		if msgType == websocket.TextMessage {
			if strings.Contains(string(data), "Path:turn.end") {
				break
			}
			continue
		}
		if msgType == websocket.BinaryMessage && len(data) >= 2 {
			hdrLen := int(data[0])<<8 | int(data[1])
			start := 2 + hdrLen
			if start < len(data) {
				pcmOut.Write(data[start:])
			}
		}
	}
	if pcmOut.Len() == 0 {
		return nil, errors.New("edge tts returned empty audio")
	}
	return pcmOut.Bytes(), nil
}

func generateSecMSGEC() string {
	// Windows filetime epoch offset (1601-01-01 to 1970-01-01) in seconds: 11644473600
	unixNow := time.Now().UTC().Unix()
	ticks := float64(unixNow+11644473600) * 10000000.0
	rounded := int64(ticks) - (int64(ticks) % 3000000000)
	strToHash := fmt.Sprintf("%d%s", rounded, edgeTrustedToken)
	sum := sha256.Sum256([]byte(strToHash))
	return strings.ToUpper(hex.EncodeToString(sum[:]))
}

func newHexUUID() string {
	var b [16]byte
	_, _ = rand.Read(b[:])
	return hex.EncodeToString(b[:])
}
