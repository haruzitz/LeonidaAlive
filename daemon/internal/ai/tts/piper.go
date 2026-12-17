package tts

import (
	"bytes"
	"context"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"strings"
	"time"
)

type PiperClient struct {
	httpClient *http.Client
}

func NewPiperClient() *PiperClient {
	return &PiperClient{httpClient: &http.Client{Timeout: 20 * time.Second}}
}

func (c *PiperClient) Synthesize(ctx context.Context, baseURL string, req SynthRequest) ([]byte, error) {
	if baseURL == "" {
		baseURL = "http://127.0.0.1:5000"
	}
	body := map[string]any{
		"text":  req.Text,
		"voice": req.VoiceID,
	}
	payload, _ := json.Marshal(body)
	httpReq, err := http.NewRequestWithContext(ctx, http.MethodPost, strings.TrimRight(baseURL, "/")+"/", bytes.NewReader(payload))
	if err != nil {
		return nil, err
	}
	httpReq.Header.Set("Content-Type", "application/json")
	resp, err := c.httpClient.Do(httpReq)
	if err != nil {
		return nil, &ProviderError{Message: err.Error()}
	}
	defer resp.Body.Close()
	raw, _ := io.ReadAll(io.LimitReader(resp.Body, 16*1024*1024))
	if resp.StatusCode >= 400 {
		return nil, &ProviderError{StatusCode: resp.StatusCode, Headers: resp.Header, Message: fmt.Sprintf("Piper HTTP %d", resp.StatusCode)}
	}
	return ParseWAVToPCM24kMono(raw)
}
