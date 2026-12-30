package main

import (
	"embed"
	"encoding/json"
	"fmt"
	"io/fs"
	"log/slog"
	"os"
	"path/filepath"
	"regexp"
	"strings"

	"github.com/QHSsss/HostsDock/internal/hosts"
	"github.com/wailsapp/wails/v3/pkg/application"
	"github.com/wailsapp/wails/v3/pkg/events"
	"github.com/wailsapp/wails/v3/pkg/updater"
	"golang.org/x/sys/windows"
)

//go:embed all:frontend/dist
var web embed.FS

//go:embed winres/icon.png
var icon []byte

var version = "dev"

func main() {
	if len(os.Args) > 1 {
		switch os.Args[1] {
		case "--apply":
			if len(os.Args) != 4 || elevatedWorker(os.Args[2], os.Args[3]) != nil {
				os.Exit(1)
			}
			return
		case "--check":
			// 发布校验不打开窗口、不写用户目录，也不访问真实 hosts。
			html, err := web.ReadFile("frontend/dist/index.html")
			files := regexp.MustCompile(`(?:src|href)="/(assets/[^"]+)"`).FindAllSubmatch(html, -1)
			if err != nil || len(files) < 2 || len(icon) < 100 {
				os.Exit(2)
			}
			for _, f := range files {
				if _, err := web.ReadFile("frontend/dist/" + string(f[1])); err != nil {
					os.Exit(3)
				}
			}
			return
		}
	}
	if err := start(); err != nil {
		msg, _ := windows.UTF16PtrFromString("启动失败：" + err.Error())
		windows.MessageBox(0, msg, windows.StringToUTF16Ptr("HostsDock"), windows.MB_OK|windows.MB_ICONERROR)
		os.Exit(1)
	}
}

func start() error {
	root, err := os.UserCacheDir()
	if err != nil {
		return err
	}
	dir := filepath.Join(root, "HostsDock")
	if err = os.MkdirAll(filepath.Join(dir, "backups"), 0700); err != nil {
		return err
	}
	systemFile, err := hosts.SystemPath()
	if err != nil {
		return err
	}
	s := &Service{baseDir: dir, profileFile: filepath.Join(dir, "profiles.json"), systemFile: systemFile, commit: writeAndFlush}
	assets, err := fs.Sub(web, "frontend/dist")
	if err != nil {
		return err
	}
	s.app = application.New(application.Options{
		Name: "HostsDock", Description: "HostsDock", Icon: icon, LogLevel: slog.LevelError,
		Services: []application.Service{application.NewService(s)},
		Assets:   application.AssetOptions{Handler: application.AssetFileServerFS(assets)},
		Windows:  application.WindowsOptions{WebviewUserDataPath: filepath.Join(dir, "WebView2")},
		SingleInstance: &application.SingleInstanceOptions{
			UniqueID:               "io.github.qhssss.hostsdock",
			OnSecondInstanceLaunch: func(application.SecondInstanceData) { s.show() },
		},
	})
	// 只在用户主动检查或开启了启动检查时联网，由设置页负责确认和进度展示。
	if err := s.app.Updater.Init(updater.Config{
		CurrentVersion: strings.TrimPrefix(version, "v"),
		Providers:      []updater.Provider{releaseSource{client: releaseClient()}},
		Window:         updater.WindowNone,
	}); err != nil {
		return err
	}
	opts := application.WebviewWindowOptions{
		Title: "HostsDock", Width: 1190, Height: 760, MinWidth: 820, MinHeight: 530, URL: "/",
		Hidden:           len(os.Args) == 2 && os.Args[1] == "--tray",
		BackgroundColour: application.NewRGB(248, 250, 254),
		Windows:          application.WindowsWindow{DisableMenu: true},
	}
	s.window = s.app.Window.NewWithOptions(opts)
	s.tray = s.app.SystemTray.New()
	s.tray.SetIcon(icon).OnClick(s.show)
	s.tray.SetTooltip("HostsDock")
	s.updateTray(Library{}, Machine{Problem: "加载中"})
	s.window.RegisterHook(events.Common.WindowClosing, func(event *application.WindowEvent) {
		if s.quitting.Load() {
			return
		}
		event.Cancel()
		// 前端加载完成前还收不到关闭事件，此时也要保留托盘入口。
		if !s.ready.Load() {
			s.window.Hide()
			return
		}
		s.window.EmitEvent("request-close", false)
	})
	return s.app.Run()
}

func (s *Service) show() {
	if s.window == nil {
		return
	}
	s.window.Show()
	if s.window.IsMinimised() {
		s.window.UnMinimise()
	}
	s.window.Focus()
}

func (s *Service) updateTray(lib Library, m Machine) {
	if s.tray == nil {
		return
	}
	s.trayMu.Lock()
	defer s.trayMu.Unlock()
	key := lib.Revision + ":" + m.Revision + ":" + m.Problem
	if key == s.traySignature {
		return
	}
	menu := s.app.NewMenu()
	label := "未启用"
	if m.Problem != "" {
		label = "状态未知"
	} else if p, ok := lib.find(m.Active); ok {
		label = p.Name
	} else if m.Active != "" {
		label = "备份配置"
	}
	s.tray.SetTooltip("HostsDock · " + label)
	menu.Add("打开 HostsDock").OnClick(func(*application.Context) { s.show() })
	menu.AddSeparator()
	for _, p := range lib.Profiles {
		if p.ID == "common" {
			continue
		}
		title := strings.ReplaceAll(p.Name, "&", "&&")
		if p.ID == m.Active {
			title = "✓  " + title
		}
		menu.Add(title).OnClick(func(*application.Context) {
			s.show()
			s.window.EmitEvent("tray-switch", p.ID)
		})
	}
	menu.Add("全部停用").SetEnabled(m.Active != "").OnClick(func(*application.Context) {
		s.show()
		s.window.EmitEvent("tray-switch", "")
	})
	menu.AddSeparator()
	menu.Add("退出").OnClick(func(*application.Context) {
		if !s.ready.Load() {
			s.quitting.Store(true)
			s.app.Quit()
			return
		}
		s.window.EmitEvent("request-close", true)
	})
	old := s.trayMenu
	s.tray.SetMenu(menu)
	s.trayMenu, s.traySignature = menu, key
	if old != nil {
		old.Destroy()
	}
}

func (s *Service) Ready() string {
	// 屏幕工作区在应用启动后才可用。拔掉外接屏时避免把窗口放在屏幕外。
	if !s.ready.CompareAndSwap(false, true) {
		return version
	}
	var b application.Rect
	if data, err := os.ReadFile(filepath.Join(s.baseDir, "window.json")); err == nil && json.Unmarshal(data, &b) == nil && b.Width >= 820 && b.Height >= 530 {
		for _, screen := range s.app.Screen.GetAll() {
			r := screen.WorkArea
			if b.X >= r.X && b.X < r.X+r.Width && b.Y >= r.Y && b.Y < r.Y+r.Height {
				b.Width, b.Height = min(b.Width, r.Width), min(b.Height, r.Height)
				b.X, b.Y = min(b.X, r.X+r.Width-b.Width), min(b.Y, r.Y+r.Height-b.Height)
				s.window.SetBounds(b)
				break
			}
		}
	}
	return version
}

func (s *Service) Close(toTray bool) {
	if !s.window.IsMinimised() && !s.window.IsMaximised() && s.window.IsVisible() {
		data, err := json.Marshal(s.window.Bounds())
		if err == nil {
			_ = saveBytes(filepath.Join(s.baseDir, "window.json"), data)
		}
	}
	if toTray {
		s.window.Hide()
		return
	}
	s.quitting.Store(true)
	go s.app.Quit()
}

func (s *Service) RegisterHotkey(key string) error {
	s.mu.Lock()
	defer s.mu.Unlock()
	if key == s.hotkey {
		return nil
	}
	if key != "" {
		if !regexp.MustCompile(`^Ctrl\+(Alt|Shift)\+[A-Z0-9]$`).MatchString(key) {
			return fmt.Errorf("快捷键格式无效")
		}
		if err := s.app.GlobalShortcut.Register(key, s.show); err != nil {
			return fmt.Errorf("快捷键 %s 可能已被占用，请换一个组合", key)
		}
	}
	if s.hotkey != "" {
		if err := s.app.GlobalShortcut.Unregister(s.hotkey); err != nil {
			if key != "" {
				_ = s.app.GlobalShortcut.Unregister(key)
			}
			return err
		}
	}
	s.hotkey = key
	return nil
}

func (s *Service) Autostart() (bool, error) {
	return s.app.Autostart.IsEnabled()
}

func (s *Service) SetAutostart(enabled bool) error {
	if !enabled {
		return s.app.Autostart.Disable()
	}
	return s.app.Autostart.EnableWithOptions(application.AutostartOptions{Arguments: []string{"--tray"}})
}
