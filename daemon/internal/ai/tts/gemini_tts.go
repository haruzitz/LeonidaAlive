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

type GeminiTTSClient struct {
	httpClient *http.Client
}

func NewGeminiTTSClient() *GeminiTTSClient {
	return &GeminiTTSClient{httpClient: &http.Client{Timeout: 30 * time.Second}}
}

func (c *GeminiTTSClient) Synthesize(ctx context.Context, baseURL, apiKey, model string, req SynthRequest) ([]byte, error) {
	if baseURL == "" {
		baseURL = "https://generativelanguage.googleapis.com/v1beta"
	}
	if model == "" {
		model = "gemini-2.5-flash-preview-tts"
	}
	voiceName := req.VoiceID
	if voiceName == "" {
		voiceName = "Puck"
	}

	promptText := req.Text
	if req.StylePrompt != "" || req.Emotion != "" {
		promptText = fmt.Sprintf("[Direção de voz: %s; humor: %s] %s", req.StylePrompt, req.Emotion, req.Text)
	}

	body := map[string]any{
		"contents": []map[string]any{
			{
				"parts": []map[string]string{{"text": promptText}},
			},
		},
		"generationConfig": map[string]any{
			"responseModalities": []string{"AUDIO"},
			"speechConfig": map[string]any{
				"voiceConfig": map[string]any{
					"prebuiltVoiceConfig": map[string]string{
						"voiceName": voiceName,
					},
				},
			},
		},
	}

	payload, _ := json.Marshal(body)
	endpoint := fmt.Sprintf("%s/models/%s:generateContent?key=%s", strings.TrimRight(baseURL, "/"), model, apiKey)
	httpReq, err := http.NewRequestWithContext(ctx, http.MethodPost, endpoint, bytes.NewReader(payload))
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
		return nil, &ProviderError{StatusCode: resp.StatusCode, Headers: resp.Header, Message: fmt.Sprintf("Gemini TTS HTTP %d: %s", resp.StatusCode, string(raw))}
	}

	var parsed struct {
		Candidates []struct {
			Content struct {
				Parts []struct {
					InlineData struct {
						MimeType string `json:"mimeType"`
						Data     string `json:"data"`
					} `json:"inlineData"`
				} `json:"parts"`
			} `json:"content"`
		} `json:"candidates"`
	}
	if err := json.Unmarshal(raw, &parsed); err != nil {
		return nil, err
	}
	for _, cand := range parsed.Candidates {
		for _, part := range cand.Content.Parts {
			if part.InlineData.Data == "" {
				continue
			}
			audioBytes, err := base64.StdEncoding.DecodeString(part.InlineData.Data)
			if err != nil {
				return nil, err
			}
			if strings.Contains(strings.ToLower(part.InlineData.MimeType), "wav") || (len(audioBytes) > 4 && string(audioBytes[:4]) == "RIFF") {
				return ParseWAVToPCM24kMono(audioBytes)
			}
			// Gemini returns audio/L16;rate=24000 raw PCM little-endian by default
			return audioBytes, nil
		}
	}
	return nil, &ProviderError{StatusCode: 500, Message: "Gemini TTS returned no audio data"}
}
