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

type ElevenLabsClient struct {
	httpClient *http.Client
}

func NewElevenLabsClient() *ElevenLabsClient {
	return &ElevenLabsClient{httpClient: &http.Client{Timeout: 30 * time.Second}}
}

func (c *ElevenLabsClient) Synthesize(ctx context.Context, baseURL, apiKey, model string, req SynthRequest) ([]byte, error) {
	if baseURL == "" {
		baseURL = "https://api.elevenlabs.io/v1"
	}
	if model == "" {
		model = "eleven_multilingual_v2"
	}
	voiceID := req.VoiceID
	if voiceID == "" {
		voiceID = "21m00Tcm4TlvDq8ikWAM"
	}
	body := map[string]any{
		"text":     req.Text,
		"model_id": model,
		"voice_settings": map[string]any{
			"stability":        0.45,
			"similarity_boost": 0.78,
		},
	}
	payload, _ := json.Marshal(body)
	endpoint := fmt.Sprintf("%s/text-to-speech/%s?output_format=pcm_24000", strings.TrimRight(baseURL, "/"), voiceID)
	httpReq, err := http.NewRequestWithContext(ctx, http.MethodPost, endpoint, bytes.NewReader(payload))
	if err != nil {
		return nil, err
	}
	httpReq.Header.Set("Content-Type", "application/json")
	httpReq.Header.Set("xi-api-key", apiKey)

	resp, err := c.httpClient.Do(httpReq)
	if err != nil {
		return nil, &ProviderError{Message: err.Error()}
	}
	defer resp.Body.Close()

	raw, _ := io.ReadAll(io.LimitReader(resp.Body, 16*1024*1024))
	if resp.StatusCode >= 400 {
		return nil, &ProviderError{StatusCode: resp.StatusCode, Headers: resp.Header, Message: fmt.Sprintf("ElevenLabs HTTP %d: %s", resp.StatusCode, string(raw))}
	}
	if len(raw) == 0 {
		return nil, &ProviderError{StatusCode: 500, Message: "ElevenLabs returned empty PCM"}
	}
	return raw, nil
}
