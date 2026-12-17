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
	return &GeminiTTSClient{httpClient: &http.Client{Timeout: 10 * time.Second}}
}

func (c *GeminiTTSClient) Synthesize(ctx context.Context, baseURL, apiKey, model string, req SynthRequest) ([]byte, error) {
	if baseURL == "" {
		baseURL = "https://generativelanguage.googleapis.com/v1beta"
	}
	// Strip /openai suffix if user configured Gemini chat base_url with /openai
	nativeBase := strings.TrimSuffix(strings.TrimRight(baseURL, "/"), "/openai")

	primary := strings.TrimPrefix(strings.TrimSpace(model), "models/")
	if primary == "" || !strings.Contains(primary, "tts") {
		primary = "gemini-3.8-flash-tts"
	}

	var modelsToTry []string
	seen := make(map[string]bool)
	for _, cand := range []string{primary, "gemini-3.8-flash-lite-tts", "gemini-2.5-flash-preview-tts"} {
		if cand != "" && !seen[cand] {
			seen[cand] = true
			modelsToTry = append(modelsToTry, cand)
		}
	}

	var lastErr error
	for _, m := range modelsToTry {
		if ctx.Err() != nil {
			if lastErr != nil {
				return nil, lastErr
			}
			return nil, ctx.Err()
		}
		pcm, err := c.synthesizeWithModel(ctx, nativeBase, apiKey, m, req)
		if err == nil && len(pcm) > 0 {
			return pcm, nil
		}
		lastErr = err
		if ctx.Err() != nil || errors.Is(err, context.DeadlineExceeded) {
			break
		}
		var pe *ProviderError
		if errors.As(err, &pe) && (pe.StatusCode == 404 || pe.StatusCode == 400 || pe.StatusCode >= 500) {
			continue
		}
		break
	}
	return nil, lastErr
}

func (c *GeminiTTSClient) synthesizeWithModel(ctx context.Context, nativeBase, apiKey, model string, req SynthRequest) ([]byte, error) {
	voiceName := strings.TrimSpace(req.VoiceID)
	if voiceName == "" {
		voiceName = "Puck"
	}

	style := strings.TrimSpace(req.StylePrompt)
	if req.Emotion != "" && req.Emotion != "neutro" {
		if style != "" {
			style = style + " Humor: " + req.Emotion + "."
		} else {
			style = "Fale em português do Brasil natural com humor " + req.Emotion + "."
		}
	}

	if strings.Contains(model, "3.8") {
		// Verified Gemini 3.8 TTS schema (speech_metadata.style + voiceConfig.voice)
		pcm, err := c.postGenerateAudio(ctx, nativeBase, apiKey, model, buildGemini38Body(req.Text, voiceName, style))
		if err == nil && len(pcm) > 0 {
			return pcm, nil
		}
		var pe *ProviderError
		if errors.As(err, &pe) && pe.StatusCode == http.StatusBadRequest {
			// Fallback to prebuiltVoiceConfig if endpoint expects 2.5-style schema
			return c.postGenerateAudio(ctx, nativeBase, apiKey, model, buildGeminiPrebuiltBody(req.Text, voiceName))
		}
		return nil, err
	}

	return c.postGenerateAudio(ctx, nativeBase, apiKey, model, buildGeminiPrebuiltBody(req.Text, voiceName))
}

func buildGemini38Body(text, voiceName, style string) map[string]any {
	part := map[string]any{"text": text}
	if style != "" {
		part["speech_metadata"] = map[string]string{"style": style}
	}
	return map[string]any{
		"contents": []map[string]any{
			{
				"role":  "user",
				"parts": []map[string]any{part},
			},
		},
		"generationConfig": map[string]any{
			"responseModalities": []string{"AUDIO"},
			"speechConfig": map[string]any{
				"voiceConfig": map[string]any{
					"voice": voiceName,
				},
			},
		},
	}
}

func buildGeminiPrebuiltBody(text, voiceName string) map[string]any {
	return map[string]any{
		"contents": []map[string]any{
			{
				"role":  "user",
				"parts": []map[string]string{{"text": text}},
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
}

func (c *GeminiTTSClient) postGenerateAudio(ctx context.Context, nativeBase, apiKey, model string, body map[string]any) ([]byte, error) {
	payload, _ := json.Marshal(body)
	endpoint := fmt.Sprintf("%s/models/%s:generateContent", nativeBase, model)
	httpReq, err := http.NewRequestWithContext(ctx, http.MethodPost, endpoint, bytes.NewReader(payload))
	if err != nil {
		return nil, err
	}
	httpReq.Header.Set("Content-Type", "application/json")
	k := strings.TrimSpace(apiKey)
	if k != "" {
		if strings.HasPrefix(k, "ya29.") {
			httpReq.Header.Set("Authorization", "Bearer "+k)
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
		return nil, &ProviderError{
			StatusCode: resp.StatusCode,
			Headers:    resp.Header,
			Message:    fmt.Sprintf("Gemini TTS (%s) HTTP %d: %s", model, resp.StatusCode, string(raw)),
		}
	}

	var parsed struct {
		Candidates []struct {
			FinishReason string `json:"finishReason"`
			Content      struct {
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
			mime := strings.ToLower(part.InlineData.MimeType)
			if strings.Contains(mime, "wav") || (len(audioBytes) > 4 && string(audioBytes[:4]) == "RIFF") {
				return ParseWAVToPCM24kMono(audioBytes)
			}
			switch {
			case strings.Contains(mime, "rate=16000"):
				return resampleLinear16(audioBytes, 16000, 24000), nil
			case strings.Contains(mime, "rate=22050"):
				return resampleLinear16(audioBytes, 22050, 24000), nil
			case strings.Contains(mime, "rate=44100"):
				return resampleLinear16(audioBytes, 44100, 24000), nil
			case strings.Contains(mime, "rate=48000"):
				return resampleLinear16(audioBytes, 48000, 24000), nil
			default:
				return audioBytes, nil
			}
		}
	}
	return nil, &ProviderError{StatusCode: 500, Message: "Gemini TTS returned no audio data"}
}
