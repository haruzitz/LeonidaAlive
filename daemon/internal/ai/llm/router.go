package llm

import (
	"context"
	"errors"
	"fmt"
	"net/http"
	"time"

	"github.com/haruzitz/leonida-alive/daemon/internal/ai/pool"
)

// Router executes streaming LLM requests across the Key Pool with Reasoning Guard and 429/413 failover.
type Router struct {
	pool         *pool.Pool
	gemini       Client
	openaiCompat Client
}

func NewRouter(p *pool.Pool) *Router {
	return &Router{
		pool:         p,
		gemini:       NewGeminiClient(),
		openaiCompat: NewOpenAICompatClient(),
	}
}

// NewRouterWithClients allows unit testing with mock LLM clients.
func NewRouterWithClients(p *pool.Pool, gemini, openai Client) *Router {
	return &Router{pool: p, gemini: gemini, openaiCompat: openai}
}

func (r *Router) StreamRole(ctx context.Context, role string, req StreamRequest, compactFn func([]Message) []Message) (StreamResult, error) {
	cands := r.pool.CandidatesForRole(role)
	if len(cands) == 0 {
		return StreamResult{}, errors.New("nenhuma chave ou provedor local habilitado para o papel " + role)
	}

	var lastErr error
	msgs := req.Messages
	for _, cand := range cands {
		if ctx.Err() != nil {
			return StreamResult{}, ctx.Err()
		}
		client := r.openaiCompat
		if cand.Provider.ID == "gemini" {
			client = r.gemini
		}

		attemptReq := req
		attemptReq.Model = cand.Model
		attemptReq.Messages = msgs

		// Buffer tokens for the current candidate ONLY until first non-empty token is emitted,
		// so a Reasoning Guard empty failure never leaks partial garbage.
		t0 := time.Now()
		res, err := client.StreamChat(ctx, cand.Provider.BaseURL, cand.PlainKey, attemptReq)
		if err == nil && res.Text != "" {
			res.ProviderID = cand.Provider.ID
			res.Model = cand.Model
			res.LatencyMs = time.Since(t0).Milliseconds()
			r.pool.ReportSuccess(cand.KeyID, res.LatencyMs)
			return res, nil
		}

		lastErr = err
		var pe *ProviderError
		if errors.As(err, &pe) {
			if pe.EmptyBody {
				// Reasoning Guard: model returned content:"" — try next candidate without penalizing key harshly.
				r.pool.ReportFailure(cand.KeyID, 500, nil, pe.Message)
				continue
			}
			r.pool.ReportFailure(cand.KeyID, pe.StatusCode, http.Header(pe.Headers), pe.Message)
			if pe.StatusCode == http.StatusRequestEntityTooLarge && compactFn != nil {
				msgs = compactFn(msgs)
			}
		} else if err != nil {
			r.pool.ReportFailure(cand.KeyID, 0, nil, err.Error())
		}
	}
	if lastErr == nil {
		lastErr = errors.New("todos os provedores falharam")
	}
	return StreamResult{}, fmt.Errorf("failover exaurido (%s): %w", role, lastErr)
}

func (r *Router) CompleteRole(ctx context.Context, role string, messages []Message, temp float64, maxTokens int) (StreamResult, error) {
	return r.StreamRole(ctx, role, StreamRequest{
		Messages:    messages,
		Temperature: temp,
		MaxTokens:   maxTokens,
	}, nil)
}
