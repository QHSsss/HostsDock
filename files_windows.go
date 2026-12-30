package main

import (
	"errors"
	"os"
	"path/filepath"
	"regexp"
	"slices"
	"strings"

	"github.com/QHSsss/HostsDock/internal/hosts"
	"golang.org/x/sys/windows/registry"
)

type Imported struct {
	Name    string `json:"name"`
	Content string `json:"content"`
}

func (s *Service) Import(system bool) (Imported, error) {
	path := s.systemFile
	name := "系统配置"
	if !system {
		chosen, err := s.app.Dialog.OpenFile().AttachToWindow(s.window).SetTitle("导入配置").AddFilter("配置文本", "*.txt;*.hosts;*.conf").AddFilter("所有文件", "*.*").PromptForSingleSelection()
		if err != nil || chosen == "" {
			return Imported{}, err
		}
		path = chosen
		name = strings.TrimSuffix(filepath.Base(path), filepath.Ext(path))
	}
	raw, err := hosts.Read(path, hosts.MaxFile)
	if err != nil {
		return Imported{}, err
	}
	doc, err := hosts.Parse(raw)
	if err != nil {
		return Imported{}, err
	}
	content, err := importText(doc.Base)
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
