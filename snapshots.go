package main

import (
	"encoding/base64"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"regexp"
	"slices"
	"strings"
	"time"
	"unicode"
	"unicode/utf8"

	"github.com/QHSsss/HostsDock/internal/hosts"
)

type Backup struct {
	File     string `json:"file"`
	Date     string `json:"date"`
	Size     int64  `json:"size"`
	Manual   bool   `json:"manual"`
	Label    string `json:"label"`
	modified time.Time
}

type Snapshot struct {
	Content  string `json:"content"`
	Format   string `json:"format"`
	Revision string `json:"revision"`
	Path     string `json:"path"`
	Size     int    `json:"size"`
}

type RestoreRequest struct {
	File     string `json:"file"`
	Revision string `json:"revision"`
	Scope    string `json:"scope"`
}

// 兼容旧版自动备份。备注编码后只能占一个文件名片段，不能影响目标目录。
var backupName = regexp.MustCompile(`^\d{8}-\d{6}-[a-f0-9]{24}(-manual(?:-([a-zA-Z0-9_-]{1,128}))?)?\.bak$`)

func (s *Service) Backups() ([]Backup, error) {
	entries, err := os.ReadDir(filepath.Join(s.baseDir, "backups"))
	if err != nil {
		return nil, err
	}
	result := []Backup{}
	for _, e := range entries {
		parts := backupName.FindStringSubmatch(e.Name())
		if !e.Type().IsRegular() || parts == nil {
			continue
		}
		item, err := e.Info()
		if err != nil {
			return nil, err
		}
		label, err := base64.RawURLEncoding.DecodeString(parts[2])
		if err != nil || !utf8.Valid(label) {
			continue
		}
		result = append(result, Backup{
			File: e.Name(), Date: item.ModTime().Format("2006-01-02 15:04:05"),
			Size: item.Size(), Label: string(label), Manual: parts[1] != "", modified: item.ModTime(),
		})
	}
	// 同一秒内也可能备份多次，不能按随机文件名推断最新一份。
	slices.SortStableFunc(result, func(a, b Backup) int { return b.modified.Compare(a.modified) })
	return result, nil
}

func (s *Service) saveBackup(raw []byte, manual bool, label string) (string, error) {
	name := time.Now().Format("20060102-150405") + "-" + randomID()
	if manual {
		name += "-manual"
		if label != "" {
			name += "-" + base64.RawURLEncoding.EncodeToString([]byte(label))
		}
	}
	name += ".bak"
	// 手动备份与写入前备份都保存原始字节，不能把预览用的转码文本写进备份。
	if err := saveBytes(filepath.Join(s.baseDir, "backups", name), raw); err != nil {
		return "", fmt.Errorf("备份失败：%w", err)
	}
	return name, nil
}

func (s *Service) BackupCurrent(label string) (string, error) {
	label = strings.TrimSpace(label)
	if utf8.RuneCountInString(label) > 24 || strings.IndexFunc(label, unicode.IsControl) >= 0 {
		return "", errors.New("备份备注最多 24 个字符，不能含有控制字符")
	}
	if !s.write.TryLock() {
		return "", errors.New("正在写入或备份，请稍后重试")
	}
	defer s.write.Unlock()
	raw, err := hosts.Read(s.systemFile, hosts.MaxFile)
	if err != nil {
		return "", err
	}
	if _, _, err = displayText(raw); err != nil {
		return "", err
	}
	return s.saveBackup(raw, true, label)
}

func (s *Service) DeleteBackup(file, revision string) error {
	// 查看时空编号代表当前系统文件，删除入口只接受完整的备份编号。
	if !backupName.MatchString(file) || revision == "" {
		return errors.New("请先选择并查看要删除的备份")
	}
	if !s.write.TryLock() {
		return errors.New("正在写入或备份，请稍后再删除")
	}
	defer s.write.Unlock()
	s.mu.Lock()
	defer s.mu.Unlock()
	if err := deleteBackupFile(filepath.Join(s.baseDir, "backups"), file, revision); err != nil {
		return err
	}
	// 失效对应的恢复预览，避免同名文件重新出现后复用旧确认。
	if s.pending != nil && s.pending.restore != nil && strings.EqualFold(s.pending.restore.File, file) {
		s.pending = nil
	}
	return nil
}

// 空编号固定读取系统文件，非空编号只能读取本应用备份目录内的普通文件。
func (s *Service) snapshotBytes(file string) ([]byte, error) {
	if file == "" {
		return hosts.Read(s.systemFile, hosts.MaxFile)
	}
	if !backupName.MatchString(file) {
		return nil, errors.New("备份编号无效")
	}
	return hosts.Read(filepath.Join(s.baseDir, "backups", file), hosts.MaxFile)
}

func (s *Service) ReadSnapshot(file string) (Snapshot, error) {
	raw, err := s.snapshotBytes(file)
	if err != nil {
		return Snapshot{}, err
	}
	content, format, err := displayText(raw)
	if err != nil {
		return Snapshot{}, err
	}
	return Snapshot{Content: content, Format: format, Revision: hosts.Digest(raw), Path: s.systemFile, Size: len(raw)}, nil
}

func (s *Service) SnapshotProfile(file, revision string) (Imported, error) {
	raw, err := s.snapshotBytes(file)
	if err != nil {
		return Imported{}, err
	}
	if hosts.Digest(raw) != revision {
		return Imported{}, errors.New("文件已发生变化，请重新读取后再另存")
	}
	doc, err := hosts.Parse(raw)
	if err != nil {
		return Imported{}, err
	}
	// 另存为配置时保留正在生效的映射，去掉应用专用的边界行，防止下次嵌套写入。
	data := doc.Base
	if rules := doc.Rules(); rules != "" {
		base, _, err := displayText(doc.Base)
		if err != nil {
			return Imported{}, err
		}
		if base != "" && !strings.HasSuffix(base, "\n") {
			base += "\n"
		}
		data = []byte(base + rules + "\n")
	}
	content, err := importText(data)
	if err != nil {
		return Imported{}, err
	}
	name := "当前 hosts"
	if file != "" {
		name = "备份配置"
	}
	return Imported{name, content}, nil
}

func (s *Service) backupForRestore(request RestoreRequest) ([]byte, error) {
	if request.File == "" || (request.Scope != "full" && request.Scope != "managed") {
		return nil, errors.New("请先选择备份和恢复范围")
	}
	data, err := s.snapshotBytes(request.File)
	if err != nil {
		return nil, err
	}
	if hosts.Digest(data) != request.Revision {
		return nil, errors.New("备份文件已变化，请重新读取后再预览")
	}
	return data, nil
}
