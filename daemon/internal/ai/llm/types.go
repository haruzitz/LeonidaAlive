package llm

import "context"

type Message struct {
	Role            string `json:"role"` // system | user | assistant
	Content         string `json:"content"`
	ImageBase64JPEG string `json:"image_base64_jpeg,omitempty"`
}

type StreamRequest struct {
	Model       string
	Messages    []Message
	Temperature float64
	MaxTokens   int
	OnToken     func(delta string)
}

type StreamResult struct {
	Text         string
	ProviderID   string
	Model        string
	LatencyMs    int64
	WasEmpty     bool
	WasReasoning bool
}

type ProviderError struct {
	StatusCode int
	Headers    map[string][]string
	Message    string
	EmptyBody  bool
}

func (e *ProviderError) Error() string {
	return e.Message
}

type Client interface {
	StreamChat(ctx context.Context, baseURL, apiKey string, req StreamRequest) (StreamResult, error)
}
