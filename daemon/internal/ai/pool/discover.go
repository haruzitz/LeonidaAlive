package pool

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net/http"
	"sort"
	"strings"
	"time"
)

// DiscoverModels queries the provider's live /models API so users never depend on hardcoded model names.
func (p *Pool) DiscoverModels(ctx context.Context, providerID string) ([]string, error) {
	p.mu.Lock()
	pr, ok := p.providers[providerID]
	p.mu.Unlock()
	if !ok {
		return nil, fmt.Errorf("provedor desconhecido: %s", providerID)
	}

	if providerID == "edge_tts" {
		return []string{
			"pt-BR-AntonioNeural",
			"pt-BR-FranciscaNeural",
			"pt-BR-ThalitaMultilingualNeural",
			"pt-BR-FabioNeural",
			"pt-BR-DonatoNeural",
			"pt-BR-GiovannaNeural",
		}, nil
	}

	var apiKey string
	if pr.RequiresKey {
		cands := p.CandidatesForProvider(providerID, "")
		if len(cands) == 0 {
			return nil, errors.New("adicione ao menos uma chave ativa neste provedor para listar modelos")
		}
		apiKey = cands[0].PlainKey
	}

	baseURL := strings.TrimRight(pr.BaseURL, "/")
	endpoint := baseURL + "/models"
	req, err := http.NewRequestWithContext(ctx, http.MethodGet, endpoint, nil)
	if err != nil {
		return nil, err
	}
	if apiKey != "" {
		if providerID == "gemini" && !strings.HasSuffix(baseURL, "/openai") {
			if strings.HasPrefix(apiKey, "AQ.") || strings.HasPrefix(apiKey, "ya29.") {
				req.Header.Set("Authorization", "Bearer "+apiKey)
			}
			req.Header.Set("x-goog-api-key", apiKey)
		} else if providerID == "elevenlabs" {
			req.Header.Set("xi-api-key", apiKey)
		} else {
			req.Header.Set("Authorization", "Bearer "+apiKey)
		}
	}

	client := &http.Client{Timeout: 12 * time.Second}
	resp, err := client.Do(req)
	if err != nil {
		return nil, err
	}
	defer resp.Body.Close()

	raw, _ := io.ReadAll(io.LimitReader(resp.Body, 2*1024*1024))
	if resp.StatusCode >= 400 {
		return nil, fmt.Errorf("HTTP %d: %s", resp.StatusCode, trimErr(string(raw)))
	}

	seen := make(map[string]bool)
	var models []string

	// Format 1: OpenAI-compatible {"data": [{"id": "..."}]}
	var oai struct {
		Data []struct {
			ID string `json:"id"`
		} `json:"data"`
	}
	if json.Unmarshal(raw, &oai) == nil && len(oai.Data) > 0 {
		for _, m := range oai.Data {
			id := strings.TrimPrefix(strings.TrimSpace(m.ID), "models/")
			if id != "" && !seen[id] {
				seen[id] = true
				models = append(models, id)
			}
		}
	}

	// Format 2: Gemini native {"models": [{"name": "models/gemini-..."}]}
	if len(models) == 0 {
		var gem struct {
			Models []struct {
				Name string `json:"name"`
				ID   string `json:"id"`
			} `json:"models"`
		}
		if json.Unmarshal(raw, &gem) == nil && len(gem.Models) > 0 {
			for _, m := range gem.Models {
				id := m.Name
				if id == "" {
					id = m.ID
				}
				id = strings.TrimPrefix(strings.TrimSpace(id), "models/")
				if id != "" && !seen[id] {
					seen[id] = true
					models = append(models, id)
				}
			}
		}
	}

	// Format 3: ElevenLabs array [{"model_id": "..."}]
	if len(models) == 0 {
		var el []struct {
			ModelID string `json:"model_id"`
		}
		if json.Unmarshal(raw, &el) == nil && len(el) > 0 {
			for _, m := range el {
				if m.ModelID != "" && !seen[m.ModelID] {
					seen[m.ModelID] = true
					models = append(models, m.ModelID)
				}
			}
		}
	}

	if len(models) == 0 {
		return nil, errors.New("nenhum modelo retornado pelo endpoint /models")
	}
	sort.Strings(models)
	return models, nil
}
