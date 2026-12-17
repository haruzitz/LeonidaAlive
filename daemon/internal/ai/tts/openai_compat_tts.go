package tts

import (
	"bytes"
	"context"
	"encoding/json"
	"fmt"
	"io"
	"mime/multipart"
	"net/http"
	"os"
	"path/filepath"
	"strings"
	"time"
)

// OpenAICompatTTSClient serves OpenAI TTS as well as local/self-hosted open-source ElevenLabs rivals:
// Kokoro-FastAPI, Chatterbox TTS API, Qwen3-TTS, F5-TTS, Orpheus-TTS, and PocketTTS.
type OpenAICompatTTSClient struct {
	httpClient *http.Client
}

func NewOpenAICompatTTSClient() *OpenAICompatTTSClient {
	return &OpenAICompatTTSClient{httpClient: &http.Client{Timeout: 35 * time.Second}}
}

func (c *OpenAICompatTTSClient) Synthesize(ctx context.Context, providerID, baseURL, apiKey, model string, req SynthRequest) ([]byte, error) {
	// If the voice has a local reference .wav directory and the backend is a zero-shot cloner,
	// prefer multipart cloning when ref.wav exists.
	if req.CloneWav != "" && (providerID == "chatterbox" || providerID == "f5_tts" || providerID == "qwen3_tts") {
		if refPath := findFirstWav(req.CloneWav); refPath != "" {
			if pcm, err := c.synthesizeCloneMultipart(ctx, baseURL, apiKey, model, req.Text, refPath); err == nil {
				return pcm, nil
			}
		}
	}

	voice := req.VoiceID
	if voice == "" {
		voice = "alloy"
	}
	body := map[string]any{
		"model":           model,
		"input":           req.Text,
		"voice":           voice,
		"response_format": "wav",
	}
	if req.StylePrompt != "" && providerID == "openai" {
		body["instructions"] = req.StylePrompt
	}
	payload, _ := json.Marshal(body)
	endpoint := strings.TrimRight(baseURL, "/") + "/audio/speech"
	httpReq, err := http.NewRequestWithContext(ctx, http.MethodPost, endpoint, bytes.NewReader(payload))
	if err != nil {
		return nil, err
	}
	httpReq.Header.Set("Content-Type", "application/json")
	if apiKey != "" {
		httpReq.Header.Set("Authorization", "Bearer "+apiKey)
	}

	resp, err := c.httpClient.Do(httpReq)
	if err != nil {
		return nil, &ProviderError{Message: err.Error()}
	}
	defer resp.Body.Close()

	raw, _ := io.ReadAll(io.LimitReader(resp.Body, 16*1024*1024))
	if resp.StatusCode >= 400 {
		return nil, &ProviderError{StatusCode: resp.StatusCode, Headers: resp.Header, Message: fmt.Sprintf("%s TTS HTTP %d: %s", providerID, resp.StatusCode, string(raw))}
	}
	if len(raw) >= 4 && string(raw[:4]) == "RIFF" {
		return ParseWAVToPCM24kMono(raw)
	}
	return raw, nil
}

func (c *OpenAICompatTTSClient) synthesizeCloneMultipart(ctx context.Context, baseURL, apiKey, model, text, refWavPath string) ([]byte, error) {
	wavData, err := os.ReadFile(refWavPath)
	if err != nil {
		return nil, err
	}
	var body bytes.Buffer
	mw := multipart.NewWriter(&body)
	_ = mw.WriteField("input", text)
	_ = mw.WriteField("text", text)
	_ = mw.WriteField("model", model)
	_ = mw.WriteField("language", "pt")
	_ = mw.WriteField("response_format", "wav")
	fw, err := mw.CreateFormFile("reference_audio", filepath.Base(refWavPath))
	if err != nil {
		return nil, err
	}
	_, _ = fw.Write(wavData)
	_ = mw.Close()

	endpoint := strings.TrimRight(baseURL, "/") + "/audio/speech/clone"
	httpReq, err := http.NewRequestWithContext(ctx, http.MethodPost, endpoint, &body)
	if err != nil {
		return nil, err
	}
	httpReq.Header.Set("Content-Type", mw.FormDataContentType())
	if apiKey != "" {
		httpReq.Header.Set("Authorization", "Bearer "+apiKey)
	}

	resp, err := c.httpClient.Do(httpReq)
	if err != nil {
		return nil, err
	}
	defer resp.Body.Close()
	raw, _ := io.ReadAll(io.LimitReader(resp.Body, 16*1024*1024))
	if resp.StatusCode >= 400 {
		return nil, fmt.Errorf("clone HTTP %d", resp.StatusCode)
	}
	if len(raw) >= 4 && string(raw[:4]) == "RIFF" {
		return ParseWAVToPCM24kMono(raw)
	}
	return raw, nil
}

func findFirstWav(dirOrFile string) string {
	info, err := os.Stat(dirOrFile)
	if err != nil {
		return ""
	}
	if !info.IsDir() {
		return dirOrFile
	}
	entries, err := os.ReadDir(dirOrFile)
	if err != nil {
		return ""
	}
	for _, e := range entries {
		if !e.IsDir() && strings.EqualFold(filepath.Ext(e.Name()), ".wav") {
			return filepath.Join(dirOrFile, e.Name())
		}
	}
	return ""
}
