package main

import (
	"bytes"
	"errors"
	"fmt"
	"path/filepath"
	"slices"
	"strings"
	"sync"
	"sync/atomic"

	"github.com/QHSsss/HostsDock/internal/hosts"
	"github.com/wailsapp/wails/v3/pkg/application"
)

type Machine struct {
	Active        string `json:"active"`
	Revision      string `json:"revision"`
	Changed       bool   `json:"changed"`
	CommonChanged bool   `json:"commonChanged"`
	MissingGap    bool   `json:"missingGap"`
	Problem       string `json:"problem"`
}

type CommonDiff struct {
	Before string `json:"before"`
	After  string `json:"after"`
}

type Preview struct {
	Token        string      `json:"token"`
	Before       string      `json:"before"`
	After        string      `json:"after"`
	Target       string      `json:"target"`
	BeforeFormat string      `json:"beforeFormat"`
	AfterFormat  string      `json:"afterFormat"`
	Common       *CommonDiff `json:"common,omitempty"`
}

type Outcome struct {
	Machine   Machine `json:"machine"`
	Cancelled bool    `json:"cancelled"`
	Warning   string  `json:"warning"`
}

type pendingChange struct {
	token           string
	change          hosts.Change
	libraryRevision string
	expectedSystem  string
	restore         *RestoreRequest
	original        []byte
}

type Service struct {
	mu            sync.Mutex
	write         sync.Mutex
	updateMu      sync.Mutex
	offered       string
	baseDir       string
	profileFile   string
	systemFile    string
	pending       *pendingChange
	commit        func(hosts.Change) (string, error)
	app           *application.App
	window        *application.WebviewWindow
	tray          *application.SystemTray
	trayMenu      *application.Menu
	traySignature string
	trayMu        sync.Mutex
	ready         atomic.Bool
	quitting      atomic.Bool
	hotkey        string
}

func (s *Service) machine(lib Library) Machine {
	raw, err := hosts.Read(s.systemFile, hosts.MaxFile)
	if err != nil {
		return Machine{Problem: fmt.Sprintf("无法读取系统 hosts：%v", err)}
	}
	doc, err := hosts.Parse(raw)
	if err != nil {
		return Machine{Problem: err.Error()}
	}
	expected, err := lib.rules(doc.Active)
	changed := err != nil || doc.Rules() != expected
	commonChanged := changed
	if doc.Common != nil {
		commonChanged = *doc.Common != strings.TrimRight(hosts.Normalise(lib.Profiles[0].Content), "\n")
	}
	// 单独应用公共规则时，保留系统原文就是预期结果。
	if doc.Active != "" && doc.Active != "common" && (!doc.Whole || len(doc.Base) != 0) {
		changed = true
	}
	return Machine{
		Active: doc.Active, Revision: doc.Revision, Changed: changed || commonChanged,
		CommonChanged: commonChanged, MissingGap: doc.MissingGap,
	}
}

func (s *Service) Open() (Library, error) {
	s.mu.Lock()
	defer s.mu.Unlock()
	return loadLibrary(s.profileFile)
}

func (s *Service) Inspect() (Machine, error) {
	s.mu.Lock()
	defer s.mu.Unlock()
	lib, err := loadLibrary(s.profileFile)
	if err != nil {
		return Machine{}, err
	}
	m := s.machine(lib)
	s.updateTray(lib, m)
	return m, nil
}

func (s *Service) Save(next Library) (Library, error) {
	if !s.write.TryLock() {
		return Library{}, errors.New("正在切换环境，请稍后保存")
	}
	defer s.write.Unlock()
	s.mu.Lock()
	defer s.mu.Unlock()
	current, err := loadLibrary(s.profileFile)
	if err != nil {
		return Library{}, err
	}
	if current.Revision != next.Revision {
		return Library{}, errors.New("本地配置已被其他程序修改，请先导出编辑内容，再重新打开软件")
	}
	// 同时新增和移除配置时数量可能不变，必须按编号判断正在使用的环境是否被删除。
	kept := make(map[string]bool, len(next.Profiles))
	for _, p := range next.Profiles {
		kept[p.ID] = true
	}
	if slices.ContainsFunc(current.Profiles, func(p Profile) bool { return !kept[p.ID] }) {
		m := s.machine(current)
		if m.Problem != "" {
			return Library{}, errors.New(m.Problem)
		}
		if _, wasActive := current.find(m.Active); wasActive && !kept[m.Active] {
			return Library{}, errors.New("请先停用当前环境，再删除配置")
		}
	}
	updated, err := writeProfiles(s.profileFile, next.Profiles)
	if err != nil {
		return Library{}, err
	}
	s.pending = nil
	s.updateTray(updated, s.machine(updated))
	return updated, nil
}

const originalFile = "before-switch.bin"

func (s *Service) originalHosts(external []byte) ([]byte, error) {
	// 原文件独立于可删除的历史备份。校验失败时不能把空内容当成原文件写回。
	data, err := hosts.Read(filepath.Join(s.baseDir, originalFile), hosts.MaxFile+65)
	checksum, raw, ok := bytes.Cut(data, []byte("\n"))
	if err != nil || !ok || string(checksum) != hosts.Digest(raw) {
		return nil, errors.New("找不到完整的切换前原文件，已停止写入。请从「备份与恢复」预览并恢复整份文件")
	}
	// 整份切换之后，其他程序仍可能在标记外追加内容。停用时一并保留。
	if len(external) != 0 {
		if len(raw) != 0 && raw[len(raw)-1] != '\n' {
			raw = append(raw, '\r', '\n')
		}
		raw = append(raw, external...)
	}
	return raw, nil
}

func (s *Service) Preview(id string, restore *RestoreRequest, revision, libraryRevision string) (Preview, error) {
	s.mu.Lock()
	defer s.mu.Unlock()
	s.pending = nil
	lib, err := loadLibrary(s.profileFile)
	if err != nil {
		return Preview{}, err
	}
	if lib.Revision != libraryRevision {
		return Preview{}, errors.New("本地配置已变化，请重新打开软件")
	}
	raw, err := hosts.Read(s.systemFile, hosts.MaxFile)
	if err != nil {
		return Preview{}, err
	}
	doc, err := hosts.Parse(raw)
	if err != nil {
		return Preview{}, err
	}
	if revision != doc.Revision {
		return Preview{}, hosts.ErrChanged
	}
	change := hosts.Change{Revision: revision, Target: id}
	var commonDiff *CommonDiff
	startsWhole := false
	if restore != nil {
		if id != "" {
			return Preview{}, errors.New("恢复备份时不能同时切换环境")
		}
		data, err := s.backupForRestore(*restore)
		if err != nil {
			return Preview{}, err
		}
		archived, err := hosts.Parse(data)
		if err != nil {
			return Preview{}, err
		}
		if restore.Scope == "full" {
			// 整份恢复只接受本地已选备份，前端不能直接提交文件内容。
			change.Full = data
			startsWhole = archived.Whole && !doc.Whole
		} else {
			change.Target, change.Common, change.Content = archived.Active, archived.Common, archived.Content
		}
	} else if id == "common" {
		common := strings.TrimRight(hosts.Normalise(lib.Profiles[0].Content), "\n")
		commonDiff = &CommonDiff{After: common}
		if doc.Active == "" {
			// 没有启用环境时只追加公共区，原始系统映射仍然有效。
			change.Content = common
		} else {
			// 旧版文件只借助已保存配置定位边界，实际写入始终取当前文件里的环境。
			saved, _ := lib.find(doc.Active)
			change.Target = ""
			change.Full, commonDiff.Before, err = doc.UpdateCommon(common, saved.Content)
			if errors.Is(err, hosts.ErrNoRules) && doc.Active == "common" {
				// 旧版可能用公共规则覆盖过整份文件。还原原件时必须展示完整差异。
				if doc.Whole {
					commonDiff = nil
				} else {
					commonDiff.After = ""
				}
			} else if err != nil {
				return Preview{}, err
			}
		}
	} else if id != "" {
		profile, ok := lib.find(id)
		if !ok {
			return Preview{}, errors.New("该配置已不存在，请刷新配置列表")
		}
		change.Replace = true
		startsWhole = !doc.Whole
		change.Common, change.Content = &lib.Profiles[0].Content, profile.Content
	}
	if doc.Whole && change.Full == nil && change.Target == "" {
		change.Full, err = s.originalHosts(doc.Base)
		if err != nil {
			return Preview{}, err
		}
	}
	next, err := doc.Render(change)
	if id == "common" && errors.Is(err, hosts.ErrNoRules) {
		return Preview{}, errors.New("公共规则中没有可应用的域名映射，系统文件保持不变")
	}
	if err != nil {
		return Preview{}, err
	}
	if bytes.Equal(raw, next) {
		if restore != nil {
			return Preview{}, errors.New("所选范围与当前文件一致，无需恢复。仍可查看备份原文")
		}
		return Preview{}, errors.New("当前已经是这份配置，无需再次写入")
	}
	// 公共规则默认只对比更新段，两个全文页签仍展示写入前后的真实文件。
	view := Preview{Token: randomID(), Target: change.Target, Common: commonDiff}
	if commonDiff != nil && doc.Active != "" && (doc.Active != "common" || commonDiff.After != "") {
		view.Target = doc.Active
	}
	view.Before, view.BeforeFormat, err = displayText(raw)
	if err != nil {
		return Preview{}, err
	}
	view.After, view.AfterFormat, err = displayText(next)
	if err != nil {
		return Preview{}, err
	}
	plan := &pendingChange{token: view.Token, change: change, libraryRevision: lib.Revision, expectedSystem: hosts.Digest(next)}
	if startsWhole {
		// 旧版文件只取软件标记外的原文。连续切换环境不能覆盖第一次保存的原件。
		plan.original = append([]byte(hosts.Digest(doc.Base)+"\n"), doc.Base...)
	}
	if restore != nil {
		source := *restore
		plan.restore = &source
	}
	s.pending = plan
	return view, nil
}

func (s *Service) Apply(token string) (Outcome, error) {
	if !s.write.TryLock() {
		return Outcome{}, errors.New("已有切换在进行中")
	}
	defer s.write.Unlock()
	s.mu.Lock()
	if token == "" || s.pending == nil || token != s.pending.token {
		s.mu.Unlock()
		return Outcome{}, errors.New("预览已失效，请重新核对")
	}
	// 同一预览只能提交一次；等待系统授权时不占用读取配置的锁。
	plan := s.pending
	s.pending = nil
	s.mu.Unlock()
	lib, err := loadLibrary(s.profileFile)
	if err != nil {
		return Outcome{}, err
	}
	if lib.Revision != plan.libraryRevision {
		return Outcome{}, errors.New("配置已变化，请重新预览")
	}
	if plan.restore != nil {
		if _, err := s.backupForRestore(*plan.restore); err != nil {
			return Outcome{}, err
		}
	}
	raw, err := hosts.Read(s.systemFile, hosts.MaxFile)
	if err != nil {
		return Outcome{}, err
	}
	if hosts.Digest(raw) != plan.change.Revision {
		return Outcome{}, hosts.ErrChanged
	}
	if _, err = s.saveBackup(raw, false, ""); err != nil {
		return Outcome{}, fmt.Errorf("已停止写入，%w", err)
	}
	if plan.original != nil {
		if err := saveBytes(filepath.Join(s.baseDir, originalFile), plan.original); err != nil {
			return Outcome{}, fmt.Errorf("无法保存切换前的原文件，已停止写入：%w", err)
		}
	}
	warning, err := s.commit(plan.change)
	if errors.Is(err, errCancelled) {
		return Outcome{Machine: s.machine(lib), Cancelled: true}, nil
	} else if err != nil {
		return Outcome{}, err
	}
	out := Outcome{Machine: s.machine(lib), Warning: warning}
	s.updateTray(lib, out.Machine)
	if out.Machine.Problem != "" || out.Machine.Revision != plan.expectedSystem {
		out.Warning = "已执行写入，但系统文件状态已变化，请再核对"
	}
	return out, nil
}
