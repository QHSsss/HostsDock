import { Call, Events, Updater, Window, type CancellablePromise } from '@wailsio/runtime'

export const colors = { blue: '蓝色', jade: '青绿', violet: '紫色', orange: '橙色', rose: '玫红', slate: '灰色' }
export type Color = keyof typeof colors

export interface Profile {
  id: string
  name: string
  color: Color
  content: string
}
export interface Library {
  profiles: Profile[]
  revision: string
}
export interface UpdateInfo {
  version: string
  size: number
}
export interface Machine {
  active: string
  revision: string
  changed: boolean
  commonChanged: boolean
  missingGap: boolean
  problem: string
}
export interface Preview {
  token: string
  before: string
  after: string
  target: string
  beforeFormat: string
  afterFormat: string
  common?: { before: string, after: string }
}
export interface Backup {
  file: string
  date: string
  size: number
  manual: boolean
  label: string
}
export interface Snapshot {
  content: string
  revision: string
  format: string
  path: string
  size: number
}
export interface RestoreRequest {
  file: string
  revision: string
  scope: 'full' | 'managed'
}
interface Outcome {
  machine: Machine
  warning: string
  cancelled: boolean
}

interface Service {
  Ready(): string
  CheckForUpdate(): UpdateInfo | null
  DownloadUpdate(version: string): void
  InstallUpdate(version: string): void
  Open(): Library
  Inspect(): Machine
  Fonts(): string[]
  Save(library: Library): Library
  Import(): Pick<Profile, 'name'|'content'>
  Export(profile: Profile): boolean
  Preview(id: string, restore: RestoreRequest | null, revision: string, libraryRevision: string): Preview
  Apply(token: string): Outcome
  Backups(): Backup[]
  BackupCurrent(label: string): string
  DeleteBackup(file: string, revision: string): void
  ReadSnapshot(file: string): Snapshot
  SnapshotProfile(file: string, revision: string): Pick<Profile, 'name'|'content'>
  SetAutostart(enabled: boolean): void
  Autostart(): boolean
  RegisterHotkey(key: string): void
  Close(toTray: boolean): void
}

export function call<K extends keyof Service>(method: K, ...args: Parameters<Service[K]>): CancellablePromise<ReturnType<Service[K]>> {
  return Call.ByName('main.Service.' + method, ...args)
}

export function updateProgress(report: (percent: number) => void) {
  return Events.On(Updater.Events.DownloadProgress, ({ data }) => {
    if (data?.total > 0 && Number.isFinite(data.written)) report(Math.min(100, Math.floor(100 * data.written / data.total)))
  })
}

export function desktopEvents(switchTo: (id: string) => void, close: (exit: boolean) => void) {
  const offSwitch = Events.On('tray-switch', e => switchTo(e.data))
  const offClose = Events.On('request-close', e => close(e.data))
  return () => { offSwitch(); offClose() }
}

export function bringToFront() {
  return Window.Show().then(() => Window.Focus())
}
