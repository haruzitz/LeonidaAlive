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

type OpenAICompatClient struct {
	httpClient *http.Client
}

func NewOpenAICompatClient() *OpenAICompatClient {
	return &OpenAICompatClient{
		httpClient: &http.Client{Timeout: 40 * time.Second},
	}
}

func (c *OpenAICompatClient) StreamChat(ctx context.Context, baseURL, apiKey string, req StreamRequest) (StreamResult, error) {
	t0 := time.Now()
	endpoint := strings.TrimRight(baseURL, "/") + "/chat/completions"
	body := map[string]any{
		"model":       req.Model,
		"messages":    req.Messages,
		"temperature": req.Temperature,
		"max_tokens":  req.MaxTokens,
		"stream":      true,
	}
	payload, _ := json.Marshal(body)
	httpReq, err := http.NewRequestWithContext(ctx, http.MethodPost, endpoint, bytes.NewReader(payload))
	if err != nil {
		return StreamResult{}, err
	}
	httpReq.Header.Set("Content-Type", "application/json")
	if apiKey != "" {
		httpReq.Header.Set("Authorization", "Bearer "+apiKey)
	}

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
	var sawReasoning bool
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
			Choices []struct {
				Delta struct {
					Content          string `json:"content"`
					ReasoningContent string `json:"reasoning_content"`
				} `json:"delta"`
			} `json:"choices"`
		}
		if json.Unmarshal([]byte(data), &chunk) != nil {
			continue
		}
		for _, ch := range chunk.Choices {
			if ch.Delta.ReasoningContent != "" {
				sawReasoning = true
			}
			if ch.Delta.Content != "" {
				full.WriteString(ch.Delta.Content)
				if req.OnToken != nil {
					req.OnToken(ch.Delta.Content)
				}
			}
		}
	}
	if err := scanner.Err(); err != nil && full.Len() == 0 {
		return StreamResult{}, &ProviderError{StatusCode: 0, Message: err.Error()}
	}
	txt := strings.TrimSpace(full.String())
	if txt == "" {
		return StreamResult{WasEmpty: true, WasReasoning: sawReasoning}, &ProviderError{
			StatusCode: 200,
			EmptyBody:  true,
			Message:    "provider returned empty content (reasoning guard triggered)",
		}
	}
	return StreamResult{
		Text:      txt,
		Model:     req.Model,
		LatencyMs: time.Since(t0).Milliseconds(),
	}, nil
}
