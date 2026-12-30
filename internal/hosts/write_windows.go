package hosts

import (
	"bytes"
	"errors"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"runtime"
	"unsafe"

	"golang.org/x/sys/windows"
)

func SystemPath() (string, error) {
	root, err := windows.GetSystemDirectory()
	if err != nil {
		return "", err
	}
	return filepath.Join(root, "drivers", "etc", "hosts"), nil
}

func Read(path string, limit int64) ([]byte, error) {
	info, err := os.Lstat(path)
	if err != nil {
		return nil, err
	}
	if !info.Mode().IsRegular() {
		return nil, errors.New("只允许读取普通文件")
	}
	file, err := os.Open(path)
	if err != nil {
		return nil, err
	}
	defer file.Close()
	data, err := io.ReadAll(io.LimitReader(file, limit+1))
	if err == nil && int64(len(data)) > limit {
		return nil, fmt.Errorf("文件超过 %d MB", limit>>20)
	}
	return data, err
}

var replaceFile = windows.NewLazySystemDLL("kernel32.dll").NewProc("ReplaceFileW")

// 特权写入只有一个固定目标，不能由前端传入路径。
func WriteSystem(change Change) error {
	target, err := SystemPath()
	if err != nil {
		return err
	}
	return replaceRules(target, change)
}

func replaceRules(path string, change Change) error {
	// 同一目标只允许一个进程进入比对和替换过程，进程退出后互斥体自动释放。
	name := windows.StringToUTF16Ptr(`Global\HostsDock.SystemWrite.` + Digest([]byte(path)))
	lock, err := windows.CreateMutex(nil, false, name)
	if lock != 0 {
		defer windows.CloseHandle(lock)
	}
	if err != nil {
		return errors.New("已有切换任务在进行，请稍后重试")
	}
	target, err := windows.UTF16PtrFromString(path)
	if err != nil {
		return err
	}
	// 允许系统正常读取和最终的原子替换，拒绝并发打开写句柄。
	handle, err := windows.CreateFile(target, windows.GENERIC_READ, windows.FILE_SHARE_READ|windows.FILE_SHARE_DELETE, nil, windows.OPEN_EXISTING, windows.FILE_FLAG_OPEN_REPARSE_POINT, 0)
	if err != nil {
		return fmt.Errorf("无法锁定 hosts 文件：%w", err)
	}
	file := os.NewFile(uintptr(handle), path)
	defer file.Close()
	var info windows.ByHandleFileInformation
	if err = windows.GetFileInformationByHandle(handle, &info); err != nil {
		return err
	}
	if info.FileAttributes&(windows.FILE_ATTRIBUTE_REPARSE_POINT|windows.FILE_ATTRIBUTE_DIRECTORY|windows.FILE_ATTRIBUTE_READONLY) != 0 || info.NumberOfLinks != 1 {
		return errors.New("hosts 是只读文件、链接或特殊文件，已停止写入")
	}
	old, err := io.ReadAll(io.LimitReader(file, MaxFile+1))
	if err != nil {
		return err
	}
	doc, err := Parse(old)
	if err != nil {
		return err
	}
	next, err := doc.Render(change)
	if err != nil {
		return err
	}
	if bytes.Equal(old, next) {
		return nil
	}

	tmp, err := os.CreateTemp(filepath.Dir(path), ".hostsdock-*.tmp")
	if err != nil {
		return err
	}
	defer os.Remove(tmp.Name())
	_, err = tmp.Write(next)
	if err == nil {
		err = tmp.Sync()
	}
	if closeErr := tmp.Close(); err == nil {
		err = closeErr
	}
	if err != nil {
		return err
	}
	// 等待管理员授权及写临时文件期间，别的编辑器也可能通过重命名换掉目标。
	opened, err := file.Stat()
	if err != nil {
		return err
	}
	current, err := os.Lstat(path)
	if err != nil || !os.SameFile(opened, current) {
		return ErrChanged
	}
	replacement, err := windows.UTF16PtrFromString(tmp.Name())
	if err != nil {
		return err
	}
	// ReplaceFileW 保留系统文件的权限，不采用清空后重写。
	ok, _, callErr := replaceFile.Call(uintptr(unsafe.Pointer(target)), uintptr(unsafe.Pointer(replacement)), 0, 0, 0, 0)
	runtime.KeepAlive(target)
	runtime.KeepAlive(replacement)
	if ok == 0 {
		return fmt.Errorf("替换 hosts 失败：%w", callErr)
	}
	return nil
}
