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

func isReasoningModel(model string) bool {
	m := strings.ToLower(strings.TrimSpace(model))
	return strings.Contains(m, "gpt-oss") ||
		strings.Contains(m, "qwen3") ||
		strings.Contains(m, "qwen/") ||
		strings.Contains(m, "deepseek-r1") ||
		strings.Contains(m, "deepseek-reasoner") ||
		strings.HasPrefix(m, "o1") ||
		strings.HasPrefix(m, "o3") ||
		strings.HasPrefix(m, "o4")
}

func buildOpenAIBody(baseURL string, req StreamRequest, compatFallback bool) (map[string]any, bool) {
	maxTok := req.MaxTokens
	reasoning := isReasoningModel(req.Model)
	if reasoning && maxTok < 1024 {
		// Prevent internal reasoning tokens from exhausting max_tokens and returning empty content
		maxTok = 1024
	}

	body := map[string]any{
		"model":       req.Model,
		"messages":    req.Messages,
		"temperature": req.Temperature,
		"stream":      true,
	}

	if compatFallback || !reasoning {
		body["max_tokens"] = maxTok
		return body, false
	}

	lowHost := strings.ToLower(baseURL)
	lowModel := strings.ToLower(req.Model)
	if strings.Contains(lowHost, "groq.com") {
		body["max_completion_tokens"] = maxTok
		if strings.Contains(lowModel, "qwen") {
			body["reasoning_effort"] = "none"
		} else {
			body["reasoning_effort"] = "low"
		}
		return body, true
	}

	body["max_tokens"] = maxTok
	if strings.Contains(lowModel, "gpt-oss") || strings.HasPrefix(lowModel, "o1") || strings.HasPrefix(lowModel, "o3") || strings.HasPrefix(lowModel, "o4") {
		body["reasoning_effort"] = "low"
		return body, true
	}
	return body, false
}

func (c *OpenAICompatClient) StreamChat(ctx context.Context, baseURL, apiKey string, req StreamRequest) (StreamResult, error) {
	body, usedExtended := buildOpenAIBody(baseURL, req, false)
	res, err := c.doStream(ctx, baseURL, apiKey, req, body)
	if err != nil && usedExtended {
		if pe, ok := err.(*ProviderError); ok && pe.StatusCode == http.StatusBadRequest {
			// Fallback cleanly if an OpenAI-compatible server rejects reasoning_effort / max_completion_tokens
			stdBody, _ := buildOpenAIBody(baseURL, req, true)
			return c.doStream(ctx, baseURL, apiKey, req, stdBody)
		}
	}
	return res, err
}

func (c *OpenAICompatClient) doStream(ctx context.Context, baseURL, apiKey string, req StreamRequest, body map[string]any) (StreamResult, error) {
	t0 := time.Now()
	endpoint := strings.TrimRight(baseURL, "/") + "/chat/completions"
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
	var thinkPend strings.Builder
	inThink := false
	decidedStart := false
	var sawReasoning bool

	emitClean := func(s string) {
		if s == "" {
			return
		}
		full.WriteString(s)
		if req.OnToken != nil {
			req.OnToken(s)
		}
	}

	feedContent := func(delta string) {
		if delta == "" {
			return
		}
		if !decidedStart {
			thinkPend.WriteString(delta)
			cur := thinkPend.String()
			trimmed := strings.TrimLeft(cur, " \t\r\n")
			if trimmed == "" {
				return
			}
			if strings.HasPrefix("<think>", trimmed) && len(trimmed) < len("<think>") {
				return
			}
			decidedStart = true
			thinkPend.Reset()
			if strings.HasPrefix(trimmed, "<think>") {
				inThink = true
				sawReasoning = true
				rest := trimmed[len("<think>"):]
				if idx := strings.Index(rest, "</think>"); idx >= 0 {
					inThink = false
					emitClean(strings.TrimLeft(rest[idx+len("</think>"):], " \t\r\n"))
				} else {
					thinkPend.WriteString(rest)
				}
				return
			}
			emitClean(cur)
			return
		}
		if inThink {
			thinkPend.WriteString(delta)
			cur := thinkPend.String()
			if idx := strings.Index(cur, "</think>"); idx >= 0 {
				inThink = false
				thinkPend.Reset()
				emitClean(strings.TrimLeft(cur[idx+len("</think>"):], " \t\r\n"))
			}
			return
		}
		emitClean(delta)
	}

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
					Reasoning        string `json:"reasoning"`
					ReasoningContent string `json:"reasoning_content"`
				} `json:"delta"`
			} `json:"choices"`
		}
		if json.Unmarshal([]byte(data), &chunk) != nil {
			continue
		}
		for _, ch := range chunk.Choices {
			if ch.Delta.ReasoningContent != "" || ch.Delta.Reasoning != "" {
				sawReasoning = true
			}
			if ch.Delta.Content != "" {
				feedContent(ch.Delta.Content)
			}
		}
	}
	if !decidedStart && !inThink && thinkPend.Len() > 0 {
		emitClean(thinkPend.String())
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
