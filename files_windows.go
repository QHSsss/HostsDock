package main

import (
	"errors"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"regexp"
	"slices"
	"strings"

	"github.com/QHSsss/HostsDock/internal/hosts"
	"golang.org/x/sys/windows"
	"golang.org/x/sys/windows/registry"
)

type Imported struct {
	Name    string `json:"name"`
	Content string `json:"content"`
}

func deleteBackupFile(dir, name, revision string) error {
	// 固定备份目录，不跟随目录链接，也不允许删除过程中调换目录。
	parent, err := windows.CreateFile(windows.StringToUTF16Ptr(dir), windows.FILE_READ_ATTRIBUTES,
		windows.FILE_SHARE_READ|windows.FILE_SHARE_WRITE, nil, windows.OPEN_EXISTING,
		windows.FILE_FLAG_BACKUP_SEMANTICS|windows.FILE_FLAG_OPEN_REPARSE_POINT, 0)
	if err != nil {
		return fmt.Errorf("无法打开备份目录：%w", err)
	}
	defer windows.CloseHandle(parent)
	var info windows.ByHandleFileInformation
	if err = windows.GetFileInformationByHandle(parent, &info); err != nil || info.FileAttributes&(windows.FILE_ATTRIBUTE_DIRECTORY|windows.FILE_ATTRIBUTE_REPARSE_POINT) != windows.FILE_ATTRIBUTE_DIRECTORY {
		return errors.New("备份目录无效或指向其他位置，已停止删除")
	}

	path := filepath.Join(dir, name)
	handle, err := windows.CreateFile(windows.StringToUTF16Ptr(path), windows.GENERIC_READ|windows.DELETE,
		0, nil, windows.OPEN_EXISTING, windows.FILE_FLAG_OPEN_REPARSE_POINT, 0)
	if errors.Is(err, windows.ERROR_FILE_NOT_FOUND) {
		return errors.New("这份备份已不存在，请重新读取列表")
	}
	if errors.Is(err, windows.ERROR_SHARING_VIOLATION) {
		return errors.New("备份正被其他程序占用，请稍后重试")
	}
	if err != nil {
		return fmt.Errorf("无法打开待删除的备份：%w", err)
	}
	file := os.NewFile(uintptr(handle), path)
	defer file.Close()
	if err = windows.GetFileInformationByHandle(handle, &info); err != nil {
		return err
	}
	if info.FileAttributes&(windows.FILE_ATTRIBUTE_REPARSE_POINT|windows.FILE_ATTRIBUTE_DIRECTORY|windows.FILE_ATTRIBUTE_READONLY) != 0 || info.NumberOfLinks != 1 {
		return errors.New("备份为只读、链接或特殊文件，已停止删除")
	}
	raw, err := io.ReadAll(io.LimitReader(file, hosts.MaxFile+1))
	if err != nil {
		return err
	}
	if len(raw) > hosts.MaxFile || hosts.Digest(raw) != revision {
		return errors.New("备份内容已变化，请重新读取并确认")
	}
	// 校验与删除使用同一独占句柄，只删除用户刚刚核对过的文件。
	remove := byte(1)
	if err = windows.SetFileInformationByHandle(handle, windows.FileDispositionInfo, &remove, 1); err != nil {
		return fmt.Errorf("删除备份失败：%w", err)
	}
	return nil
}

func (s *Service) Import() (Imported, error) {
	path, err := s.app.Dialog.OpenFile().AttachToWindow(s.window).SetTitle("导入配置").AddFilter("配置文本", "*.txt;*.hosts;*.conf").AddFilter("所有文件", "*.*").PromptForSingleSelection()
	if err != nil || path == "" {
		return Imported{}, err
	}
	name := strings.TrimSuffix(filepath.Base(path), filepath.Ext(path))
	raw, err := hosts.Read(path, hosts.MaxFile)
	if err != nil {
		return Imported{}, err
	}
	doc, err := hosts.Parse(raw)
	if err != nil {
		return Imported{}, err
	}
	// 整份替换后，实际映射都在标记内。导入时只取文本，避免嵌套软件标记。
	source := doc.Base
	if doc.Whole {
		source = []byte(doc.Rules())
	}
	content, err := importText(source)
	if err != nil {
		return Imported{}, err
	}
	return Imported{name, content}, nil
}

func (s *Service) Export(profile Profile) (bool, error) {
	if len(profile.Content) > hosts.MaxRules {
		return false, errors.New("导出内容超过 1 MB")
	}
	name := regexp.MustCompile(`[\\/:*?"<>|\x00-\x1f]`).ReplaceAllString(profile.Name, "_")
	chosen, err := s.app.Dialog.SaveFile().AttachToWindow(s.window).SetFilename(name+".txt").AddFilter("配置文本", "*.txt").PromptForSingleSelection()
	if err != nil || chosen == "" {
		return false, err
	}
	if !strings.EqualFold(filepath.Ext(chosen), ".txt") {
		return false, errors.New("文件名请使用 .txt 扩展名")
	}
	if info, err := os.Lstat(chosen); err == nil && !info.Mode().IsRegular() {
		return false, errors.New("请选择普通文本文件")
	}
	err = saveBytes(chosen, []byte(strings.ReplaceAll(hosts.Normalise(profile.Content), "\n", "\r\n")))
	return err == nil, err
}

func (s *Service) Fonts() []string {
	// 合并整机与当前用户字体列表，字体集合可能同时含有多个家族。
	names := map[string]bool{"Consolas": true, "Microsoft YaHei UI": true}
	for _, root := range []registry.Key{registry.LOCAL_MACHINE, registry.CURRENT_USER} {
		key, err := registry.OpenKey(root, `SOFTWARE\Microsoft\Windows NT\CurrentVersion\Fonts`, registry.QUERY_VALUE)
		if err != nil {
			continue
		}
		values, _ := key.ReadValueNames(-1)
		key.Close()
		for _, font := range values {
			font, _, _ = strings.Cut(font, " (")
			for _, family := range strings.Split(font, " & ") {
				family = strings.TrimSpace(family)
				if family != "" && !strings.HasPrefix(family, "@") {
					names[family] = true
				}
			}
		}
	}
	out := make([]string, 0, len(names))
	for name := range names {
		out = append(out, name)
	}
	slices.Sort(out)
	return out
}
