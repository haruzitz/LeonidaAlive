package pipeline

import (
	"regexp"
	"strings"
)

var (
	tagMoodRe    = regexp.MustCompile(`(?i)\[HUMOR:([a-zA-Zçãõáéíóú_]+)\]`)
	tagActionRe  = regexp.MustCompile(`(?i)\[ACAO:([a-zA-Z_]+)\]`)
	tagThoughtRe = regexp.MustCompile(`(?i)\[PENSAMENTO:([^\]]+)\]`)
)

// ParsedTags holds structured metadata extracted from the NPC response.
type ParsedTags struct {
	Mood    string
	Action  string
	Thought string
}

// ExtractTags strips inline [HUMOR:...], [ACAO:...], [PENSAMENTO:...] tags and returns clean spoken text.
func ExtractTags(text string) (clean string, tags ParsedTags) {
	tags.Mood = ""
	tags.Action = "nenhuma"
	if m := tagMoodRe.FindStringSubmatch(text); len(m) == 2 {
		tags.Mood = strings.ToLower(strings.TrimSpace(m[1]))
	}
	if m := tagActionRe.FindStringSubmatch(text); len(m) == 2 {
		tags.Action = strings.ToLower(strings.TrimSpace(m[1]))
	}
	if m := tagThoughtRe.FindStringSubmatch(text); len(m) == 2 {
		tags.Thought = strings.TrimSpace(m[1])
	}
	clean = tagMoodRe.ReplaceAllString(text, "")
	clean = tagActionRe.ReplaceAllString(clean, "")
	clean = tagThoughtRe.ReplaceAllString(clean, "")
	clean = strings.TrimSpace(clean)
	return clean, tags
}

// SentenceChunker splits streaming LLM tokens into speakable sentences/clauses in real time
// while withholding partial `[HUMOR:...]` prefix tags until `]` arrives.
type SentenceChunker struct {
	rawBuf        strings.Builder
	speakBuf      strings.Builder
	inTag         bool
	tagBuf        strings.Builder
	Parsed        ParsedTags
	emittedFirst  bool
}

func NewSentenceChunker() *SentenceChunker {
	return &SentenceChunker{
		Parsed: ParsedTags{Action: "nenhuma"},
	}
}

// Feed ingests a streaming token delta and returns zero or more complete sentences ready for TTS.
func (sc *SentenceChunker) Feed(delta string) []string {
	var out []string
	for _, r := range delta {
		sc.rawBuf.WriteRune(r)
		if sc.inTag {
			sc.tagBuf.WriteRune(r)
			if r == ']' {
				sc.inTag = false
				_, t := ExtractTags(sc.tagBuf.String())
				if t.Mood != "" {
					sc.Parsed.Mood = t.Mood
				}
				if t.Action != "" && t.Action != "nenhuma" {
					sc.Parsed.Action = t.Action
				}
				if t.Thought != "" {
					sc.Parsed.Thought = t.Thought
				}
				sc.tagBuf.Reset()
			}
			continue
		}
		if r == '[' {
			sc.inTag = true
			sc.tagBuf.Reset()
			sc.tagBuf.WriteRune(r)
			continue
		}
		sc.speakBuf.WriteRune(r)

		if r == '.' || r == '!' || r == '?' || r == ';' || r == '\n' {
			cur := strings.TrimSpace(sc.speakBuf.String())
			if cur != "" && !endsWithPTBRAbbreviation(cur) && len([]rune(cur)) >= 6 {
				out = append(out, cur)
				sc.speakBuf.Reset()
				sc.emittedFirst = true
			}
		} else if !sc.emittedFirst && (r == ',' || r == ':') {
			// For ultra-low time-to-first-audio (<1.8s), flush the very first clause if >= 7 words.
			cur := strings.TrimSpace(sc.speakBuf.String())
			if len(strings.Fields(cur)) >= 7 {
				out = append(out, cur)
				sc.speakBuf.Reset()
				sc.emittedFirst = true
			}
		}
	}
	return out
}

// Flush returns any remaining buffered spoken text at the end of the stream.
func (sc *SentenceChunker) Flush() string {
	if sc.inTag {
		// Unclosed '[' at end of stream; treat as normal text.
		sc.speakBuf.WriteString(sc.tagBuf.String())
		sc.tagBuf.Reset()
		sc.inTag = false
	}
	rem := strings.TrimSpace(sc.speakBuf.String())
	sc.speakBuf.Reset()
	return rem
}

func (sc *SentenceChunker) FullRaw() string {
	return strings.TrimSpace(sc.rawBuf.String())
}

func endsWithPTBRAbbreviation(s string) bool {
	lower := strings.ToLower(s)
	abbrevs := []string{"sr.", "sra.", "dr.", "dra.", "prof.", "st.", "av.", "r.", "etc.", "ex."}
	for _, a := range abbrevs {
		if strings.HasSuffix(lower, a) {
			return true
		}
	}
	return false
}
