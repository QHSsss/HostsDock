package hosts

import (
	"bytes"
	"errors"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"runtime"
	"time"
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
var errHostsBusy = errors.New("其他程序正在占用 hosts，暂时无法写入。请释放文件占用后重新应用")

// 特权写入只有一个固定目标，不能由前端传入路径。
func WriteSystem(change Change) error {
	target, err := SystemPath()
	if err != nil {
		return err
	}
	// 短暂的扫描或读取不应打断切换。每次重试都重新核对用户预览的版本。
	for _, delay := range []time.Duration{0, 100 * time.Millisecond, 250 * time.Millisecond, 500 * time.Millisecond} {
		time.Sleep(delay)
		err = replaceRules(target, change)
		if !errors.Is(err, errHostsBusy) {
			break
		}
	}
	return err
}

func openHostsForChange(path string, target *uint16, access, share uint32) (*os.File, error) {
	handle, err := windows.CreateFile(target, access, share, nil, windows.OPEN_EXISTING, windows.FILE_FLAG_OPEN_REPARSE_POINT, 0)
	if errors.Is(err, windows.ERROR_SHARING_VIOLATION) {
		return nil, errHostsBusy
	}
	if err != nil {
		return nil, fmt.Errorf("无法打开 hosts 文件：%w", err)
	}
	file := os.NewFile(uintptr(handle), path)
	var info windows.ByHandleFileInformation
	if err = windows.GetFileInformationByHandle(handle, &info); err != nil {
		file.Close()
		return nil, err
	}
	if info.FileAttributes&(windows.FILE_ATTRIBUTE_REPARSE_POINT|windows.FILE_ATTRIBUTE_DIRECTORY|windows.FILE_ATTRIBUTE_READONLY) != 0 || info.NumberOfLinks != 1 {
		file.Close()
		return nil, errors.New("hosts 是只读文件、链接或特殊文件，已停止写入")
	}
	return file, nil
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
	file, err := openHostsForChange(path, target, windows.GENERIC_READ, windows.FILE_SHARE_READ|windows.FILE_SHARE_DELETE)
	if err != nil {
		return err
	}
	defer file.Close()
	old, err := io.ReadAll(io.LimitReader(file, MaxFile+1))
	if errors.Is(err, windows.ERROR_LOCK_VIOLATION) {
		return errHostsBusy
	}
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
	// 优先原子替换，保留原文件权限。只有共享冲突才尝试原文件写入。
	ok, _, callErr := replaceFile.Call(uintptr(unsafe.Pointer(target)), uintptr(unsafe.Pointer(replacement)), 0, 0, 0, 0)
	runtime.KeepAlive(target)
	runtime.KeepAlive(replacement)
	if ok == 0 && errors.Is(callErr, windows.ERROR_SHARING_VIOLATION) {
		// 先释放自己的只读句柄，它也会阻止后续打开写句柄。
		if err := file.Close(); err != nil {
			return err
		}
		return updateSharedHosts(path, target, opened, old, next)
	}
	if ok == 0 {
		return fmt.Errorf("替换 hosts 失败：%w", callErr)
	}
	return nil
}

// 有些程序允许读写但不共享删除权，导致系统拒绝替换文件。
func updateSharedHosts(path string, target *uint16, original os.FileInfo, old, next []byte) error {
	file, err := openHostsForChange(path, target, windows.GENERIC_READ|windows.GENERIC_WRITE, windows.FILE_SHARE_READ)
	if err != nil {
		return err
	}
	defer file.Close()
	handle := windows.Handle(file.Fd())
	var lock windows.Overlapped
	if err = windows.LockFileEx(handle, windows.LOCKFILE_EXCLUSIVE_LOCK|windows.LOCKFILE_FAIL_IMMEDIATELY, 0, MaxFile+1, 0, &lock); err != nil {
		if errors.Is(err, windows.ERROR_LOCK_VIOLATION) {
			return errHostsBusy
		}
		return fmt.Errorf("无法锁定 hosts，已停止写入：%w", err)
	}
	defer windows.UnlockFileEx(handle, 0, MaxFile+1, 0, &lock)

	// 两次打开之间可能被调换文件或改写内容，必须在持锁后同时核对。
	current, err := file.Stat()
	if err != nil || !os.SameFile(original, current) {
		return ErrChanged
	}
	raw, err := io.ReadAll(io.LimitReader(file, MaxFile+1))
	if err != nil {
		return err
	}
	if !bytes.Equal(raw, old) {
		return ErrChanged
	}

	writeAndVerify := func(data []byte) error {
		// 先完整写入，再截掉旧尾部，避免打开文件时就清空原文。
		if _, err := file.WriteAt(data, 0); err != nil {
			return err
		}
		if err := file.Truncate(int64(len(data))); err != nil {
			return err
		}
		if err := file.Sync(); err != nil {
			return err
		}
		result, err := io.ReadAll(io.NewSectionReader(file, 0, MaxFile+1))
		if err != nil {
			return err
		}
		if !bytes.Equal(result, data) {
			return errors.New("写入结果与预览不一致")
		}
		return nil
	}
	if err = writeAndVerify(next); err != nil {
		if rollbackErr := writeAndVerify(old); rollbackErr != nil {
			return fmt.Errorf("写入失败，无法确认原文已恢复，请核对写入前的自动备份：%v（回退：%v）", err, rollbackErr)
		}
		return fmt.Errorf("写入失败，已恢复原文：%w", err)
	}
	return nil
}
