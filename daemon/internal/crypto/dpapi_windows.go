//go:build windows

package crypto

import (
	"crypto/sha256"
	"encoding/base64"
	"encoding/hex"
	"errors"
	"strings"
	"syscall"
	"unsafe"
)

var (
	crypt32              = syscall.NewLazyDLL("crypt32.dll")
	kernel32             = syscall.NewLazyDLL("kernel32.dll")
	procCryptProtectData = crypt32.NewProc("CryptProtectData")
	procCryptUnprotect   = crypt32.NewProc("CryptUnprotectData")
	procLocalFree        = kernel32.NewProc("LocalFree")
)

type dataBlob struct {
	cbData uint32
	pbData *byte
}

// ProtectKey encrypts a plaintext API key using Windows DPAPI (CurrentUser scope).
func ProtectKey(plaintext string) (string, error) {
	trimmed := strings.TrimSpace(plaintext)
	if trimmed == "" {
		return "", errors.New("empty api key")
	}
	inBytes := []byte(trimmed)
	inBlob := dataBlob{
		cbData: uint32(len(inBytes)),
		pbData: &inBytes[0],
	}
	var outBlob dataBlob
	r1, _, err := procCryptProtectData.Call(
		uintptr(unsafe.Pointer(&inBlob)),
		0,
		0,
		0,
		0,
		0x01, // CRYPTPROTECT_UI_FORBIDDEN
		uintptr(unsafe.Pointer(&outBlob)),
	)
	if r1 == 0 {
		return "", err
	}
	defer procLocalFree.Call(uintptr(unsafe.Pointer(outBlob.pbData)))

	cipherBytes := unsafe.Slice(outBlob.pbData, outBlob.cbData)
	return "dpapi:" + base64.StdEncoding.EncodeToString(cipherBytes), nil
}

// UnprotectKey decrypts a DPAPI-encrypted API key.
func UnprotectKey(ciphertext string) (string, error) {
	if !strings.HasPrefix(ciphertext, "dpapi:") {
		return ciphertext, nil
	}
	raw, err := base64.StdEncoding.DecodeString(strings.TrimPrefix(ciphertext, "dpapi:"))
	if err != nil || len(raw) == 0 {
		return "", errors.New("invalid dpapi ciphertext")
	}
	inBlob := dataBlob{
		cbData: uint32(len(raw)),
		pbData: &raw[0],
	}
	var outBlob dataBlob
	r1, _, err := procCryptUnprotect.Call(
		uintptr(unsafe.Pointer(&inBlob)),
		0,
		0,
		0,
		0,
		0x01,
		uintptr(unsafe.Pointer(&outBlob)),
	)
	if r1 == 0 {
		return "", err
	}
	defer procLocalFree.Call(uintptr(unsafe.Pointer(outBlob.pbData)))

	plainBytes := unsafe.Slice(outBlob.pbData, outBlob.cbData)
	return string(plainBytes), nil
}

// MaskKey returns a safe display mask (e.g., "AIza...9f3a").
func MaskKey(plaintext string) string {
	s := strings.TrimSpace(plaintext)
	if len(s) <= 8 {
		return "****"
	}
	return s[:4] + "..." + s[len(s)-4:]
}

// Fingerprint returns a short stable SHA-256 prefix for deduplicating keys without storing plaintext.
func Fingerprint(plaintext string) string {
	sum := sha256.Sum256([]byte(strings.TrimSpace(plaintext)))
	return hex.EncodeToString(sum[:8])
}
