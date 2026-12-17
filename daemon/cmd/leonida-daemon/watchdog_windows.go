package main

import (
	"context"
	"log"
	"syscall"
)

var (
	modKernel32          = syscall.NewLazyDLL("kernel32.dll")
	procOpenProcess      = modKernel32.NewProc("OpenProcess")
	procWaitSingleObject = modKernel32.NewProc("WaitForSingleObject")
	procCloseHandle      = modKernel32.NewProc("CloseHandle")
)

const (
	processSynchronize = 0x00100000
	waitInfinite       = 0xFFFFFFFF
)

// watchParentProcess monitors the host game process and triggers shutdown if it terminates.
func watchParentProcess(pid int, onExit context.CancelFunc) {
	if pid <= 0 || onExit == nil {
		return
	}
	go func() {
		h, _, _ := procOpenProcess.Call(processSynchronize, 0, uintptr(pid))
		if h == 0 {
			return
		}
		defer procCloseHandle.Call(h)
		_, _, _ = procWaitSingleObject.Call(h, waitInfinite)
		log.Printf("[LeonidaDaemon] Parent process PID=%d exited -> initiating clean shutdown", pid)
		onExit()
	}()
}
