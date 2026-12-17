package stt

import (
	"bytes"
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"mime/multipart"
	"net/http"
	"strings"
	"time"

	"github.com/haruzitz/leonida-alive/daemon/internal/ai/pool"
)

type Result struct {
	Text       string
	ProviderID string
	Model      string
	LatencyMs  int64
}

type Router struct {
	pool       *pool.Pool
	httpClient *http.Client
}

func NewRouter(p *pool.Pool) *Router {
	return &Router{
		pool:       p,
		httpClient: &http.Client{Timeout: 20 * time.Second},
	}
}

// Transcribe sends WAV 16kHz mono bytes through the STT key pool (Groq Whisper -> OpenAI -> whisper.cpp).
func (r *Router) Transcribe(ctx context.Context, wavBytes []byte, lang string) (Result, error) {
	if len(wavBytes) < 100 {
		return Result{}, errors.New("áudio muito curto")
	}
	if lang == "" {
		lang = "pt"
	} else if strings.HasPrefix(lang, "pt") {
		lang = "pt"
	} else if strings.HasPrefix(lang, "en") {
		lang = "en"
	}

	cands := r.pool.CandidatesForRole("stt")
	if len(cands) == 0 {
		return Result{}, errors.New("nenhum provedor STT configurado (adicione uma chave Groq/OpenAI ou ative whisper.cpp)")
	}

	var lastErr error
	for _, cand := range cands {
		t0 := time.Now()
		text, statusCode, hdrs, err := r.callSingle(ctx, cand, wavBytes, lang)
		if err == nil && strings.TrimSpace(text) != "" {
			lat := time.Since(t0).Milliseconds()
			r.pool.ReportSuccess(cand.KeyID, lat)
			return Result{
				Text:       strings.TrimSpace(text),
				ProviderID: cand.Provider.ID,
				Model:      cand.Model,
				LatencyMs:  lat,
			}, nil
		}
		if err != nil {
			lastErr = err
			r.pool.ReportFailure(cand.KeyID, statusCode, hdrs, err.Error())
		} else {
			lastErr = errors.New("transcrição vazia")
		}
	}
	return Result{}, fmt.Errorf("STT falhou em todos os provedores: %w", lastErr)
}

func (r *Router) callSingle(ctx context.Context, cand pool.RouteCandidate, wavBytes []byte, lang string) (string, int, http.Header, error) {
	var body bytes.Buffer
	mw := multipart.NewWriter(&body)

	fw, err := mw.CreateFormFile("file", "speech.wav")
	if err != nil {
		return "", 0, nil, err
	}
	if _, err := fw.Write(wavBytes); err != nil {
		return "", 0, nil, err
	}

	endpoint := strings.TrimRight(cand.Provider.BaseURL, "/") + "/audio/transcriptions"
	if cand.Provider.ID == "whisper_cpp" {
		endpoint = strings.TrimRight(cand.Provider.BaseURL, "/") + "/inference"
		_ = mw.WriteField("language", lang)
		_ = mw.WriteField("response_format", "json")
	} else {
		_ = mw.WriteField("model", cand.Model)
		_ = mw.WriteField("language", lang)
		_ = mw.WriteField("response_format", "json")
	}
	_ = mw.Close()

	req, err := http.NewRequestWithContext(ctx, http.MethodPost, endpoint, &body)
	if err != nil {
		return "", 0, nil, err
	}
	req.Header.Set("Content-Type", mw.FormDataContentType())
	if cand.PlainKey != "" {
		req.Header.Set("Authorization", "Bearer "+cand.PlainKey)
	}

	resp, err := r.httpClient.Do(req)
	if err != nil {
		return "", 0, nil, err
	}
	defer resp.Body.Close()
	raw, _ := io.ReadAll(io.LimitReader(resp.Body, 256*1024))
	if resp.StatusCode >= 400 {
		return "", resp.StatusCode, resp.Header, fmt.Errorf("HTTP %d: %s", resp.StatusCode, string(raw))
	}
	var parsed struct {
		Text string `json:"text"`
	}
	if err := json.Unmarshal(raw, &parsed); err != nil {
		return "", resp.StatusCode, resp.Header, err
	}
	return parsed.Text, resp.StatusCode, resp.Header, nil
}
