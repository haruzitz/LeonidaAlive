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
	"io"
	"net/http"
	"strings"
	"sync"
	"time"

	"github.com/gorilla/websocket"
)

const (
	edgeTrustedToken = "6A5AA1D4EAFF4E9FB37E23D68491D6F4"
	edgeWSSBase      = "wss://api.msedgeservices.com/tts/cognitiveservices/websocket/v1"
	edgeGECVersion   = "1-143.0.3650.75"
)

// EdgeNeuralClient connects directly to Microsoft's neural cloud TTS WebSocket (zero Windows SAPI).
// Uses audio-24khz-48kbitrate-mono-mp3 and decodes via pure-Go MP3 decoder to 24kHz mono PCM,
// enforcing a strict 6s read/handshake budget and a 2-minute 403 circuit-breaker.
type EdgeNeuralClient struct {
	dialer    *websocket.Dialer
	wsBaseURL string

	mu           sync.Mutex
	blockedUntil time.Time
	lastErr      string
}

func NewEdgeNeuralClient() *EdgeNeuralClient {
	return &EdgeNeuralClient{
		dialer: &websocket.Dialer{
			HandshakeTimeout: 5 * time.Second,
		},
		wsBaseURL: edgeWSSBase,
	}
}

func (c *EdgeNeuralClient) SetBaseURLForTest(baseURL string) {
	c.mu.Lock()
	c.wsBaseURL = strings.TrimRight(baseURL, "/")
	c.blockedUntil = time.Time{}
	c.lastErr = ""
	c.mu.Unlock()
}

func (c *EdgeNeuralClient) IsBlocked() (bool, string) {
	c.mu.Lock()
	defer c.mu.Unlock()
	if !c.blockedUntil.IsZero() && time.Now().Before(c.blockedUntil) {
		return true, c.lastErr
	}
	return false, c.lastErr
}

func (c *EdgeNeuralClient) Synthesize(ctx context.Context, req SynthRequest) ([]byte, error) {
	if blocked, msg := c.IsBlocked(); blocked {
		return nil, &ProviderError{StatusCode: http.StatusForbidden, Message: msg}
	}

	c.mu.Lock()
	baseURL := c.wsBaseURL
	c.mu.Unlock()
	if baseURL == "" {
		baseURL = edgeWSSBase
	}

	voice := strings.TrimSpace(req.VoiceID)
	if voice == "" || !strings.HasPrefix(voice, "pt-") && !strings.HasPrefix(voice, "en-") {
		voice = "pt-BR-AntonioNeural"
	}
	connID := newHexUUID()
	secGEC := generateSecMSGEC()
	url := fmt.Sprintf("%s?Ocp-Apim-Subscription-Key=%s&Sec-MS-GEC=%s&Sec-MS-GEC-Version=%s&ConnectionId=%s",
		baseURL, edgeTrustedToken, secGEC, edgeGECVersion, connID)

	hdr := http.Header{}
	hdr.Set("Origin", "chrome-extension://jdiccldimpdaibmpdkjnbmckianbfold")
	hdr.Set("User-Agent", "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/143.0.0.0 Safari/537.36 Edg/143.0.0.0")
	hdr.Set("Cookie", "muid="+strings.ToUpper(newHexUUID())+";")

	conn, resp, err := c.dialer.DialContext(ctx, url, hdr)
	if err != nil {
		status := 0
		detail := err.Error()
		if resp != nil {
			status = resp.StatusCode
			if resp.Body != nil {
				raw, _ := io.ReadAll(io.LimitReader(resp.Body, 256))
				_ = resp.Body.Close()
				if s := strings.TrimSpace(string(raw)); s != "" {
					detail = s
				}
			}
		}
		msg := fmt.Sprintf("Edge TTS falhou (%s)", detail)
		if status > 0 {
			msg = fmt.Sprintf("Edge TTS HTTP %d (%s)", status, detail)
		}
		c.mu.Lock()
		c.lastErr = msg
		if status == http.StatusForbidden || status == http.StatusUnauthorized {
			c.blockedUntil = time.Now().Add(2 * time.Minute)
		}
		c.mu.Unlock()
		return nil, &ProviderError{StatusCode: status, Message: msg}
	}
	defer conn.Close()

	c.mu.Lock()
	c.blockedUntil = time.Time{}
	c.lastErr = ""
	c.mu.Unlock()

	ts := time.Now().UTC().Format("Mon Jan 02 2006 15:04:05 GMT+0000 (Coordinated Universal Time)")
	configMsg := fmt.Sprintf(
		"X-Timestamp:%s\r\nContent-Type:application/json; charset=utf-8\r\nPath:speech.config\r\n\r\n"+
			`{"context":{"synthesis":{"audio":{"metadataoptions":{"sentenceBoundaryEnabled":"false","wordBoundaryEnabled":"false"},"outputFormat":"audio-24khz-48kbitrate-mono-mp3"}}}}`,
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

	overallDeadline := time.Now().Add(6 * time.Second)
	if dl, ok := ctx.Deadline(); ok && dl.Before(overallDeadline) {
		overallDeadline = dl
	}

	var audioOut bytes.Buffer
	for {
		if ctx.Err() != nil {
			return nil, ctx.Err()
		}
		if time.Now().After(overallDeadline) {
			if audioOut.Len() > 0 {
				break
			}
			return nil, context.DeadlineExceeded
		}
		_ = conn.SetReadDeadline(overallDeadline)
		msgType, data, err := conn.ReadMessage()
		if err != nil {
			if audioOut.Len() > 0 {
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
				audioOut.Write(data[start:])
			}
		}
	}
	rawBytes := audioOut.Bytes()
	if len(rawBytes) == 0 {
		return nil, errors.New("edge tts returned empty audio")
	}
	if IsLikelyMP3(rawBytes) {
		return DecodeMP3ToPCM24kMono(rawBytes)
	}
	if len(rawBytes) >= 4 && string(rawBytes[:4]) == "RIFF" {
		return ParseWAVToPCM24kMono(rawBytes)
	}
	return rawBytes, nil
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
