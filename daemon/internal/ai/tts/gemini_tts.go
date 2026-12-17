package tts

import (
	"bytes"
	"context"
	"encoding/base64"
	"encoding/json"
	"errors"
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
	// Strip /openai suffix if user configured Gemini chat base_url with /openai
	nativeBase := strings.TrimSuffix(strings.TrimRight(baseURL, "/"), "/openai")

	primary := strings.TrimPrefix(model, "models/")
	if primary == "" || !strings.Contains(primary, "tts") {
		primary = "gemini-3.8-flash-tts"
	}
	modelsToTry := []string{primary}
	if primary != "gemini-2.5-flash-preview-tts" {
		modelsToTry = append(modelsToTry, "gemini-2.5-flash-preview-tts")
	}

	var lastErr error
	for _, m := range modelsToTry {
		pcm, err := c.synthesizeWithModel(ctx, nativeBase, apiKey, m, req)
		if err == nil && len(pcm) > 0 {
			return pcm, nil
		}
		lastErr = err
		var pe *ProviderError
		if errors.As(err, &pe) && (pe.StatusCode == 404 || pe.StatusCode == 400) {
			// Model name not enabled on this tier -> try fallback Gemini TTS model
			continue
		}
		break
	}
	return nil, lastErr
}

func (c *GeminiTTSClient) synthesizeWithModel(ctx context.Context, nativeBase, apiKey, model string, req SynthRequest) ([]byte, error) {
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
	endpoint := fmt.Sprintf("%s/models/%s:generateContent", nativeBase, model)
	httpReq, err := http.NewRequestWithContext(ctx, http.MethodPost, endpoint, bytes.NewReader(payload))
	if err != nil {
		return nil, err
	}
	httpReq.Header.Set("Content-Type", "application/json")
	k := strings.TrimSpace(apiKey)
	if k != "" {
		if strings.HasPrefix(k, "AQ.") || strings.HasPrefix(k, "ya29.") {
			httpReq.Header.Set("Authorization", "Bearer "+k)
			httpReq.Header.Set("x-goog-api-key", k)
		} else {
			httpReq.Header.Set("x-goog-api-key", k)
		}
	}

	resp, err := c.httpClient.Do(httpReq)
	if err != nil {
		return nil, &ProviderError{Message: err.Error()}
	}
	defer resp.Body.Close()

	raw, _ := io.ReadAll(io.LimitReader(resp.Body, 16*1024*1024))
	if resp.StatusCode >= 400 {
		return nil, &ProviderError{StatusCode: resp.StatusCode, Headers: resp.Header, Message: fmt.Sprintf("Gemini TTS (%s) HTTP %d: %s", model, resp.StatusCode, string(raw))}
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
			return audioBytes, nil
		}
	}
	return nil, &ProviderError{StatusCode: 500, Message: "Gemini TTS returned no audio data"}
}
