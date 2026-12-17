//go:build windows

package ipc

import (
	"bytes"
	"context"
	"encoding/binary"
	"errors"
	"io"
	"sync"
	"syscall"
	"unsafe"
)

var (
	kernel32                 = syscall.NewLazyDLL("kernel32.dll")
	procCreateNamedPipeW     = kernel32.NewProc("CreateNamedPipeW")
	procConnectNamedPipe     = kernel32.NewProc("ConnectNamedPipe")
	procDisconnectNamedPipe  = kernel32.NewProc("DisconnectNamedPipe")
	procCreateEventW         = kernel32.NewProc("CreateEventW")
	procGetOverlappedResult  = kernel32.NewProc("GetOverlappedResult")
	procReadFile             = kernel32.NewProc("ReadFile")
	procWriteFile            = kernel32.NewProc("WriteFile")
	procCancelIoEx           = kernel32.NewProc("CancelIoEx")
)

const (
	pipeAccessDuplex    = 0x00000003
	fileFlagOverlapped  = 0x40000000
	pipeTypeByte        = 0x00000000
	pipeReadmodeByte    = 0x00000000
	pipeWait            = 0x00000000
	pipeUnlimited       = 255
	errIOPending        = syscall.Errno(997)
	errPipeConnected    = syscall.Errno(535)
)

// Server manages duplex Windows Named Pipe sessions with LeonidaAlive.asi.
type Server struct {
	pipeName string
	onFrame  func(Frame)
	onConn   func(connected bool)

	mu       sync.Mutex
	curConn  *pipeConn
	outbound chan []byte
}

func NewServer(pipeName string, onFrame func(Frame), onConn func(connected bool)) *Server {
	if pipeName == "" {
		pipeName = PipeName
	}
	return &Server{
		pipeName: pipeName,
		onFrame:  onFrame,
		onConn:   onConn,
		outbound: make(chan []byte, 256),
	}
}

func (s *Server) Send(rawFrame []byte) {
	select {
	case s.outbound <- rawFrame:
	default:
		// Drop oldest non-critical frame if buffer saturated so audio/control stays fresh
		select {
		case <-s.outbound:
		default:
		}
		select {
		case s.outbound <- rawFrame:
		default:
		}
	}
}

func (s *Server) SendJSON(opcode uint8, corrID uint32, v any) {
	raw, err := EncodeJSONFrame(opcode, corrID, v)
	if err == nil {
		s.Send(raw)
	}
}

func (s *Server) SendAudioChunk(speechID, npcHandle, seq uint32, flags, emotionID uint16, pcm []byte) {
	raw, err := EncodeAudioPCMChunk(speechID, npcHandle, seq, 24000, flags, emotionID, pcm)
	if err == nil {
		s.Send(raw)
	}
}

func (s *Server) IsConnected() bool {
	s.mu.Lock()
	defer s.mu.Unlock()
	return s.curConn != nil
}

func (s *Server) Run(ctx context.Context) error {
	utf16Name, err := syscall.UTF16PtrFromString(s.pipeName)
	if err != nil {
		return err
	}

	for {
		if ctx.Err() != nil {
			return ctx.Err()
		}
		hPipe, _, err := procCreateNamedPipeW.Call(
			uintptr(unsafe.Pointer(utf16Name)),
			pipeAccessDuplex|fileFlagOverlapped,
			pipeTypeByte|pipeReadmodeByte|pipeWait,
			pipeUnlimited,
			256*1024,
			256*1024,
			0,
			0,
		)
		if syscall.Handle(hPipe) == syscall.InvalidHandle {
			return err
		}

		conn, err := newPipeConn(syscall.Handle(hPipe))
		if err != nil {
			_ = syscall.CloseHandle(syscall.Handle(hPipe))
			return err
		}

		if err := conn.accept(ctx); err != nil {
			conn.close()
			if ctx.Err() != nil {
				return ctx.Err()
			}
			continue
		}

		s.mu.Lock()
		s.curConn = conn
		s.mu.Unlock()
		if s.onConn != nil {
			s.onConn(true)
		}

		s.serveConn(ctx, conn)

		s.mu.Lock()
		if s.curConn == conn {
			s.curConn = nil
		}
		s.mu.Unlock()
		if s.onConn != nil {
			s.onConn(false)
		}
		conn.close()
	}
}

func (s *Server) serveConn(ctx context.Context, conn *pipeConn) {
	connCtx, cancel := context.WithCancel(ctx)
	defer cancel()

	// Writer goroutine
	go func() {
		for {
			select {
			case <-connCtx.Done():
				return
			case data := <-s.outbound:
				if err := conn.writeAll(data); err != nil {
					cancel()
					return
				}
			}
		}
	}()

	// Reader loop
	for {
		if connCtx.Err() != nil {
			return
		}
		frame, err := readOverlappedFrame(conn)
		if err != nil {
			return
		}
		if s.onFrame != nil {
			s.onFrame(frame)
		}
	}
}

func readOverlappedFrame(conn *pipeConn) (Frame, error) {
	var hdr [FrameHeaderSize]byte
	if err := conn.readFull(hdr[:]); err != nil {
		return Frame{}, err
	}
	length := binary.LittleEndian.Uint32(hdr[0:4])
	if length > MaxFramePayloadLen {
		return Frame{}, errors.New("frame too large")
	}
	payload := make([]byte, length)
	if length > 0 {
		if err := conn.readFull(payload); err != nil {
			return Frame{}, err
		}
	}
	return Frame{
		Opcode:  hdr[4],
		CorrID:  binary.LittleEndian.Uint32(hdr[5:9]),
		Payload: payload,
	}, nil
}

type pipeConn struct {
	h      syscall.Handle
	rEvent syscall.Handle
	wEvent syscall.Handle
}

func newPipeConn(h syscall.Handle) (*pipeConn, error) {
	re, _, err := procCreateEventW.Call(0, 1, 0, 0)
	if re == 0 {
		return nil, err
	}
	we, _, err := procCreateEventW.Call(0, 1, 0, 0)
	if we == 0 {
		_ = syscall.CloseHandle(syscall.Handle(re))
		return nil, err
	}
	return &pipeConn{h: h, rEvent: syscall.Handle(re), wEvent: syscall.Handle(we)}, nil
}

func (c *pipeConn) accept(ctx context.Context) error {
	var ov syscall.Overlapped
	ov.HEvent = c.rEvent
	r, _, err := procConnectNamedPipe.Call(uintptr(c.h), uintptr(unsafe.Pointer(&ov)))
	if r != 0 {
		return nil
	}
	if err == errPipeConnected {
		return nil
	}
	if err != errIOPending {
		return err
	}
	done := make(chan error, 1)
	go func() {
		var transferred uint32
		ok, _, e := procGetOverlappedResult.Call(uintptr(c.h), uintptr(unsafe.Pointer(&ov)), uintptr(unsafe.Pointer(&transferred)), 1)
		if ok == 0 {
			done <- e
		} else {
			done <- nil
		}
	}()
	select {
	case <-ctx.Done():
		procCancelIoEx.Call(uintptr(c.h), uintptr(unsafe.Pointer(&ov)))
		return ctx.Err()
	case e := <-done:
		return e
	}
}

func (c *pipeConn) readFull(dst []byte) error {
	off := 0
	for off < len(dst) {
		var ov syscall.Overlapped
		ov.HEvent = c.rEvent
		var readBytes uint32
		ok, _, err := procReadFile.Call(
			uintptr(c.h),
			uintptr(unsafe.Pointer(&dst[off])),
			uintptr(len(dst)-off),
			uintptr(unsafe.Pointer(&readBytes)),
			uintptr(unsafe.Pointer(&ov)),
		)
		if ok == 0 {
			if err == errIOPending {
				ok2, _, err2 := procGetOverlappedResult.Call(uintptr(c.h), uintptr(unsafe.Pointer(&ov)), uintptr(unsafe.Pointer(&readBytes)), 1)
				if ok2 == 0 {
					return err2
				}
			} else {
				return err
			}
		}
		if readBytes == 0 {
			return io.EOF
		}
		off += int(readBytes)
	}
	return nil
}

func (c *pipeConn) writeAll(src []byte) error {
	off := 0
	for off < len(src) {
		var ov syscall.Overlapped
		ov.HEvent = c.wEvent
		var written uint32
		ok, _, err := procWriteFile.Call(
			uintptr(c.h),
			uintptr(unsafe.Pointer(&src[off])),
			uintptr(len(src)-off),
			uintptr(unsafe.Pointer(&written)),
			uintptr(unsafe.Pointer(&ov)),
		)
		if ok == 0 {
			if err == errIOPending {
				ok2, _, err2 := procGetOverlappedResult.Call(uintptr(c.h), uintptr(unsafe.Pointer(&ov)), uintptr(unsafe.Pointer(&written)), 1)
				if ok2 == 0 {
					return err2
				}
			} else {
				return err
			}
		}
		if written == 0 {
			return io.ErrShortWrite
		}
		off += int(written)
	}
	return nil
}

func (c *pipeConn) close() {
	procCancelIoEx.Call(uintptr(c.h), 0)
	procDisconnectNamedPipe.Call(uintptr(c.h))
	_ = syscall.CloseHandle(c.h)
	_ = syscall.CloseHandle(c.rEvent)
	_ = syscall.CloseHandle(c.wEvent)
}

// Helper for tests using bytes.Buffer round-trips
func ReadFrameFromBytes(b []byte) (Frame, error) {
	return DecodeFrame(bytes.NewReader(b))
}
