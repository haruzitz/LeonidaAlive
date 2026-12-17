package tts

import (
	"bytes"
	"context"
	"encoding/base64"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"strings"
	"time"
)

type InworldClient struct {
	httpClient *http.Client
}

func NewInworldClient() *InworldClient {
	return &InworldClient{httpClient: &http.Client{Timeout: 25 * time.Second}}
}

func (c *InworldClient) Synthesize(ctx context.Context, baseURL, apiKey, model string, req SynthRequest) ([]byte, error) {
	if baseURL == "" {
		baseURL = "https://api.inworld.ai/tts/v1"
	}
	if model == "" {
		model = "inworld-tts-1"
	}
	voiceID := req.VoiceID
	if voiceID == "" {
		voiceID = "Ashley"
	}
	body := map[string]any{
		"text":    req.Text,
		"voiceId": voiceID,
		"modelId": model,
		"audioConfig": map[string]any{
			"audioEncoding":   "LINEAR16",
			"sampleRateHertz": 24000,
		},
	}
	payload, _ := json.Marshal(body)
	endpoint := strings.TrimRight(baseURL, "/") + "/voice"
	httpReq, err := http.NewRequestWithContext(ctx, http.MethodPost, endpoint, bytes.NewReader(payload))
	if err != nil {
		return nil, err
	}
	httpReq.Header.Set("Content-Type", "application/json")
	httpReq.Header.Set("Authorization", "Basic "+apiKey)

	resp, err := c.httpClient.Do(httpReq)
	if err != nil {
		return nil, &ProviderError{Message: err.Error()}
	}
	defer resp.Body.Close()
	raw, _ := io.ReadAll(io.LimitReader(resp.Body, 16*1024*1024))
	if resp.StatusCode >= 400 {
		return nil, &ProviderError{StatusCode: resp.StatusCode, Headers: resp.Header, Message: fmt.Sprintf("Inworld HTTP %d: %s", resp.StatusCode, string(raw))}
	}
	var parsed struct {
		AudioContent string `json:"audioContent"`
	}
	if err := json.Unmarshal(raw, &parsed); err != nil {
		return nil, err
	}
	decoded, err := base64.StdEncoding.DecodeString(parsed.AudioContent)
	if err != nil {
		return nil, err
	}
	if len(decoded) > 4 && string(decoded[:4]) == "RIFF" {
		return ParseWAVToPCM24kMono(decoded)
	}
	return decoded, nil
}
