package llm

import (
	"bufio"
	"bytes"
	"context"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"strings"
	"time"
)

type GeminiClient struct {
	httpClient   *http.Client
	openaiCompat *OpenAICompatClient
}

func NewGeminiClient() *GeminiClient {
	return &GeminiClient{
		httpClient:   &http.Client{Timeout: 35 * time.Second},
		openaiCompat: NewOpenAICompatClient(),
	}
}

func applyGeminiAuth(req *http.Request, apiKey string) {
	k := strings.TrimSpace(apiKey)
	if k == "" {
		return
	}
	if strings.HasPrefix(k, "ya29.") {
		req.Header.Set("Authorization", "Bearer "+k)
	} else {
		req.Header.Set("x-goog-api-key", k)
	}
}

func (c *GeminiClient) StreamChat(ctx context.Context, baseURL, apiKey string, req StreamRequest) (StreamResult, error) {
	t0 := time.Now()
	if baseURL == "" {
		baseURL = "https://generativelanguage.googleapis.com/v1beta"
	}
	trimmedBase := strings.TrimRight(baseURL, "/")
	model := strings.TrimPrefix(req.Model, "models/")
	if model == "" {
		model = "gemini-3.1-flash-lite"
	}

	// Support https://generativelanguage.googleapis.com/v1beta/openai seamlessly
	if strings.HasSuffix(trimmedBase, "/openai") {
		oaiReq := req
		oaiReq.Model = model
		res, err := c.openaiCompat.StreamChat(ctx, trimmedBase, apiKey, oaiReq)
		if err == nil {
			res.ProviderID = "gemini"
		}
		return res, err
	}

	var sysParts []map[string]string
	contents := make([]map[string]any, 0, len(req.Messages))
	for _, m := range req.Messages {
		if m.Role == "system" {
			sysParts = append(sysParts, map[string]string{"text": m.Content})
			continue
		}
		role := "user"
		if m.Role == "assistant" {
			role = "model"
		}
		parts := []map[string]any{{"text": m.Content}}
		if m.ImageBase64JPEG != "" && role == "user" {
			parts = append(parts, map[string]any{
				"inlineData": map[string]string{
					"mimeType": "image/jpeg",
					"data":     m.ImageBase64JPEG,
				},
			})
		}
		contents = append(contents, map[string]any{
			"role":  role,
			"parts": parts,
		})
	}

	body := map[string]any{
		"contents": contents,
		"generationConfig": map[string]any{
			"temperature":     req.Temperature,
			"maxOutputTokens": req.MaxTokens,
		},
	}
	if len(sysParts) > 0 {
		body["systemInstruction"] = map[string]any{"parts": sysParts}
	}

	payload, _ := json.Marshal(body)
	endpoint := fmt.Sprintf("%s/models/%s:streamGenerateContent?alt=sse", trimmedBase, model)
	httpReq, err := http.NewRequestWithContext(ctx, http.MethodPost, endpoint, bytes.NewReader(payload))
	if err != nil {
		return StreamResult{}, err
	}
	httpReq.Header.Set("Content-Type", "application/json")
	applyGeminiAuth(httpReq, apiKey)

	resp, err := c.httpClient.Do(httpReq)
	if err != nil {
		return StreamResult{}, &ProviderError{StatusCode: 0, Message: err.Error()}
	}
	defer resp.Body.Close()

	if resp.StatusCode >= 400 {
		rawErr, _ := io.ReadAll(io.LimitReader(resp.Body, 1024))
		return StreamResult{}, &ProviderError{
			StatusCode: resp.StatusCode,
			Headers:    resp.Header,
			Message:    fmt.Sprintf("HTTP %d: %s", resp.StatusCode, string(rawErr)),
		}
	}

	var full strings.Builder
	var sawThoughtOnly bool
	scanner := bufio.NewScanner(resp.Body)
	scanner.Buffer(make([]byte, 0, 64*1024), 512*1024)
	for scanner.Scan() {
		line := strings.TrimSpace(scanner.Text())
		if !strings.HasPrefix(line, "data:") {
			continue
		}
		data := strings.TrimSpace(strings.TrimPrefix(line, "data:"))
		if data == "" || data == "[DONE]" {
			continue
		}
		var chunk struct {
			Candidates []struct {
				Content struct {
					Parts []struct {
						Text    string `json:"text"`
						Thought bool   `json:"thought"`
					} `json:"parts"`
				} `json:"content"`
			} `json:"candidates"`
		}
		if json.Unmarshal([]byte(data), &chunk) != nil {
			continue
		}
		for _, cand := range chunk.Candidates {
			for _, part := range cand.Content.Parts {
				if part.Thought {
					sawThoughtOnly = true
					continue
				}
				if part.Text != "" {
					full.WriteString(part.Text)
					if req.OnToken != nil {
						req.OnToken(part.Text)
					}
				}
			}
		}
	}
	if err := scanner.Err(); err != nil && full.Len() == 0 {
		return StreamResult{}, &ProviderError{StatusCode: 0, Message: err.Error()}
	}
	txt := strings.TrimSpace(full.String())
	if txt == "" {
		return StreamResult{WasEmpty: true, WasReasoning: sawThoughtOnly}, &ProviderError{
			StatusCode: 200,
			EmptyBody:  true,
			Message:    "gemini returned empty content (reasoning guard triggered)",
		}
	}
	return StreamResult{
		Text:       txt,
		ProviderID: "gemini",
		Model:      model,
		LatencyMs:  time.Since(t0).Milliseconds(),
	}, nil
}
