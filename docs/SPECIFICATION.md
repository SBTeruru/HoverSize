# HoverSize - Technical Specification Document (仕様書 改訂 1.5、対象: HoverSize 1.1.0)

Windows エクスプローラー上でフォルダーにカーソルを合わせると、配下の合計サイズ・ファイル数・フォルダー数を非同期に集計し、カーソル付近にツールチップとして表示する C++23 ネイティブ常駐ユーティリティ。ファイルにカーソルを合わせた場合は、サイズ・更新日時・種類を表示する。

---

## 1. プロジェクト概要

* **プロジェクト名**: HoverSize
* **開発言語**: C++23 (CMake の `CMAKE_CXX_STANDARD 23` で指定。MSVC では `/std:c++latest` になる)
* **ビルドシステム**: CMake 3.25+ / Ninja
* **対象コンパイラ**: MSVC (`cl.exe`) のみ (Visual Studio 2022 / 2026)
* **対象 OS**: Windows 10 1709 (Fall Creators Update) 以降 / Windows 11 (x64)
* **実行権限**: 通常権限 (`asInvoker`)。管理者権限は要求しない。管理者として実行された場合だけ、バックアップ特権で ACL に関係なく走査する (§1.1)
* **主要 API**: Win32 API, UI Automation, Shell COM API, NT Native API (`ntdll.dll`), DirectComposition + Direct2D + DirectWrite (WARP) / GDI (フォールバック)
* **外部ライブラリ** (すべて CMake の `FetchContent` でバージョンを固定して取得):
  * `moodycamel::ConcurrentQueue` v1.0.4 (並列走査のタスクキュー、本体で使用)
  * nlohmann/json v3.12.0 (`config.json` の読み書き、本体で使用。リリースの tarball を SHA256 で固定)
  * Catch2 v3.16.0 (単体テスト、`HOVERSIZE_BUILD_TESTS=ON` のときのみ)
  * Google Benchmark v1.9.5 (KPI 計測、`HOVERSIZE_BUILD_BENCHMARKS=ON` のときのみ)

### 1.1 権限モデルの決定理由

管理者権限で動かすと、通常権限 (Medium IL) の Explorer に対して `IShellWindows` などの Shell COM を操作できなくなる。パス取得を優先し、常に `asInvoker` で動作させる。管理者権限が前提の機能 (USN ジャーナルの読み取りなど) は「使えれば使う」扱いとし、使えなければ安全にフォールバックする。

* **バックアップ特権 (v1.1.0)**: 起動時に `SeBackupPrivilege` の有効化を試みる (`core::EnableBackupPrivilege()`、`OpenProcessToken` + `AdjustTokenPrivileges`)。
  * 有効にできるのは、ユーザーが「管理者として実行」したときだけ。この特権は Administrators / Backup Operators のトークンにしかなく、UAC で制限されたトークンからは外されているため。
  * 有効にできた場合: 走査でディレクトリを開くとき (`FILE_FLAG_BACKUP_SEMANTICS` / `FILE_OPEN_FOR_BACKUP_INTENT`、どちらも以前から指定済み) に ACL の読み取り制限を越えられる。システム領域や他ユーザーのフォルダーも「概算」にならずに走査できる。
  * 有効にできなかった場合 (通常の起動): エラーにせず従来通り動く。読めない項目は「一部の項目にアクセスできませんでした」を表示する。
  * 状態は「HoverSize について」に表示する (「システム領域の完全走査: 有効 / 無効」)。
  * **昇格中の外部プログラムの起動**: 管理者として実行中に「設定ファイルを開く」で `.json` の関連付けを使うと、関連付けられたアプリまで管理者権限で起動する。関連付けは HKCU にあり、同じユーザーの権限で書き換えられる。そのため昇格中は関連付けを使わず、`GetSystemDirectoryW` で得た System32 の `notepad.exe` を `CreateProcessW` にフルパスで渡して起動する (`core::IsProcessElevated()` で判定)。関連付けが無いときのメモ帳の起動も同じ方法にした (名前だけで起動すると、カレントディレクトリや PATH 上の同名の exe を拾うおそれがあるため)。
  * **注意**: 上記の通り、管理者として実行すると Explorer のパス取得 (`IShellWindows`) ができなくなるおそれがある。管理者として実行したときにパス取得が動くかは実機で確認する。動かない場合は、走査だけを昇格したプロセスで行う方式 (計画の論点 A の方式 3) を検討する。

---

## 2. 機能要件

### 2.1 対象範囲

| 対象 | 対応 | 備考 |
| :--- | :---: | :--- |
| エクスプローラーのファイル一覧 (`SHELLDLL_DefView` 配下) | ✅ | 全表示モード (詳細・一覧・アイコン等) |
| Windows 11 のタブ付きエクスプローラー | ✅ | アクティブタブを `ShellTabWindowClass` で照合 |
| エクスプローラーのナビゲーションペイン (左側のツリー) | ✅ | ピン留めした項目・ドライブも可。「ホーム」「PC」などファイルシステム外の項目は対象外 |
| デスクトップのアイコン | ✅ | 自分のデスクトップとパブリックのデスクトップ。「PC」「ごみ箱」などは対象外 |
| ファイルを開く / 保存ダイアログのファイル一覧 | ✅ | アドレスバーがファイルシステム上のフォルダーを指しているときのみ |
| ファイルを開く / 保存ダイアログのナビゲーションペイン | ❌ | ツリーをアプリのプロセスが持っていて、外から項目を引けないため |

* **対象アイテム**: ファイルシステム上のフォルダーとファイル。ZIP の中身・「PC」「ライブラリ」「ホーム」「ごみ箱」などファイルシステム外の項目では何も表示しない。
* **ドライブ**: ファイル一覧に表示された項目であれば、ネットワークドライブ・リムーバブルドライブも対象。

### 2.2 表示内容 (フォルダー)

```
┌──────────────────────────────────────────┐
│ フォルダー名 (太字)                         │
│ サイズ: 4.70 GB (ディスク上 4.77 GB)         │
│ 子フォルダー: folder1, folder2, folder3...  │  ← 直下に子フォルダーがあるときのみ
│ ファイル 1,234  /  フォルダー 56             │
│ 一部の項目にアクセスできませんでした          │  ← 状態があるときのみ
└──────────────────────────────────────────┘
```

走査中 (既定では打ち切らず、最後まで数え上げる):

```
┌──────────────────────────────────────────┐
│ フォルダー名 (太字)                         │
│ サイズ: 105 GB… (ディスク上 106 GB…)         │
│ ファイル 412,345…  /  フォルダー 61,234…     │
│ 走査中… 3.2 秒                             │
└──────────────────────────────────────────┘
```

制限時間 (`scan_timeout_ms`) を設定していて、走査がそれを超えた場合 (既定は 0 = 無制限):

```
┌──────────────────────────────────────────┐
│ フォルダー名 (太字)                         │
│ サイズ: 10.2 GB+ (ディスク上 10.5 GB+)       │
│ ファイル 123,456+  /  フォルダー 7,890+      │
│ 走査がタイムアウトしました (一部の項目のみ集計) │
└──────────────────────────────────────────┘
```

* **サイズ**: 論理サイズ (`EndOfFile`、ファイルの実データサイズの合計)。
* **ディスク上**: 割り当てサイズ (`AllocationSize`) の合計。エクスプローラーのプロパティの「ディスク上のサイズ」に相当する。
  * MFT に収まる小さなファイル・OneDrive のオンライン専用ファイルは 0 になる (エクスプローラーと同じ)。
  * NTFS 圧縮・スパースファイルでは、エクスプローラーのプロパティと一致しない場合がある (ディレクトリエントリの値を使うため)。
* **子フォルダー**: 直下の子フォルダー名を、列挙で見つかった順に最大 3 個表示する。4 個以上あれば末尾に `...` を付ける。1 つの名前は 24 文字までに切り詰める (`…`)。直下の列挙が終わった時点 (走査の最初) で表示される。
* **単位**: エクスプローラーと同じ 1024 単位・有効数字 3 桁・端数切り捨て (`バイト` / `KB` / `MB` / `GB` / `TB` / `PB`)。
* **走査中**: 途中経過を 100ms 間隔で更新し、サイズ・件数の末尾に `…` (まだ増える) を付け、「走査中… N.N 秒」(走査を始めてからの時間) を表示する。全サブツリーを走査し終えたら `…` を外して確定値にする (`ScanResult::is_complete`)。
  * 既定 (`scan_timeout_ms = 0`) では打ち切らないので、ホバーしている間は最後まで数え上げる。ホバーを外すと走査は止まる (§4.2 キャンセル)。
* **概算 (アクセス拒否)**: 読めない項目があった場合は「一部の項目にアクセスできませんでした」を表示する。
* **概算 (タイムアウト)**: 走査が制限時間を超えたら打ち切り、その時点までの集計を表示する。サイズ・件数の末尾に `+` を付け、「走査がタイムアウトしました (一部の項目のみ集計)」を表示する。
  * 打ち切った結果も通常の完了結果と同じ TTL でキャッシュする (大きなフォルダーにホバーするたびに走査し直さないため)。USN ジャーナルで変更を検知すれば無効化される。
  * `scan_timeout_ms` を 0 にすると無制限になる。
* **配色**: Windows のアプリモード (ライト / ダーク) に追従する。
* **表示位置**: 標準のツールチップと同じくカーソルの右下 (カーソル位置から x+16, y+16、96 DPI 基準で DPI に合わせて拡縮)。下に収まらなければカーソルの上に出す。作業領域からはみ出さないよう調整する。
* **標準ツールチップとの関係**: HoverSize の表示中は、エクスプローラー標準のツールチップ (情報ヒント) を画面外へ移して二重表示を防ぐ (§4.6)。HoverSize が表示されない項目 (ファイルなど) では標準ツールチップがそのまま出る。
* **DPI**: Per-Monitor V2。表示先モニターの DPI に合わせてフォント・余白を拡縮する。

### 2.3 表示内容 (ファイル)

ファイルはディレクトリ走査をせず、メタデータだけを取得してすぐに表示する (取得は実測 34 µs)。

```
┌──────────────────────────────────────────┐
│ ファイル名 (太字、拡張子付き)                │
│ サイズ: 4.70 MB (ディスク上 4.71 MB)         │
│ 更新日時: 2026/10/31 20:44                  │
│ 種類: テキスト ドキュメント (.txt)            │  ← 取得できたときのみ
└──────────────────────────────────────────┘
```

* **ファイル名**: エクスプローラーで拡張子を非表示にしていても、実際のファイル名 (拡張子付き) を表示する。
* **サイズ / ディスク上**: `GetFileInformationByHandleEx(FileStandardInfo)` の `EndOfFile` / `AllocationSize`。MFT に収まる小さなファイルは、ディスク上のサイズが数バイト (例: 8 バイト) になる (エクスプローラーのプロパティでは 0 バイトと表示される)。
* **更新日時**: 最終更新日時をローカル時刻の `YYYY/MM/DD HH:MM` 形式で表示する。
* **種類**: `SHGetFileInfoW(SHGFI_TYPENAME | SHGFI_USEFILEATTRIBUTES)` で拡張子から引いた種類名と拡張子 (例: 「テキスト ドキュメント (.txt)」)。種類名が取れなければ拡張子だけ、拡張子も無ければ行ごと省く。
* **ファイルを開かない**: 属性の読み取り権限 (`FILE_READ_ATTRIBUTES`) だけで開き、`FILE_FLAG_OPEN_REPARSE_POINT` でリンクを辿らない。中身を読めないファイルでも表示でき、OneDrive のオンライン専用ファイルのダウンロードも起きない。
* 走査の経過表示・キャッシュは使わない (毎回取得し直しても 1 ms 未満のため)。

### 2.4 集計ルール (フォルダー)

* **ジャンクション / シンボリックリンク (reparse point のディレクトリ)**: フォルダー数には数えるが、中は辿らない (二重計上・循環を防ぐ)。
* **ハードリンク**: リンクごとに数える (重複排除はしない)。
* **代替データストリーム (ADS)**: 数えない。
* **アクセス拒否のフォルダー**: スキップし、結果を「概算」とする。

### 2.5 ホバーの挙動

1. マウスが **静止 (`debounce_ms`、既定 200ms)** したらパス取得を開始する (移動中は何もしない)。
2. カーソルが **項目の矩形 (UIA の BoundingRectangle) の外へ出た**ら、表示を消して走査を打ち切る。
3. クリック・ホイール操作でも表示を消す (フォルダーを開く・スクロールでカーソル下の項目が変わるため)。
4. 同じ項目の上で止まり直した場合は、パス取得を省略する。

### 2.6 常駐 UI

* タスクトレイにアプリアイコンを表示する。右クリックメニュー:

  | 項目 | 動作 |
  | :--- | :--- |
  | HoverSize について | バージョン・設定ファイルの場所・著作権を表示する |
  | 設定ファイルを開く | `config.json` を既定のアプリで開く (`.json` の関連付けが無ければメモ帳)。消されていれば既定値で作り直してから開く。管理者として実行中は関連付けを使わず、常にメモ帳で開く (§1.1) |
  | Windows 起動時に実行 | 自動実行の登録 / 解除 (§2.8)。この exe が登録されているときにチェックが付く |
  | 一時停止 / 再開 | 一時停止中はマウスフックを外し、何も表示しない。トレイのツールチップに「(一時停止中)」と出す |
  | 終了 | |

* Explorer の再起動 (`TaskbarCreated`) 後にトレイアイコンを登録し直す。
* 多重起動を防ぐ (セッション内の名前付きミューテックス)。

### 2.7 設定ファイル (`config.json`)

* **場所**: 実行ファイルと同じフォルダーに `config.json` があればそれを使う (ポータブル運用)。無ければ `%APPDATA%\HoverSize\config.json`。
* **作成**: 起動時に無ければ既定値で作る (UTF-8、改行 CRLF)。
* **形式**: JSON (`//` コメント可)。値が無い・型が違う・範囲外のキーは既定値を使う。JSON として壊れている場合、起動時は既定値で動き、ファイルは書き換えない (利用者の書きかけを消さない)。
* **反映**: ファイルの変更を監視し (`FindFirstChangeNotification` + `RegisterWaitForSingleObject`、専用スレッドは持たない)、変更から 300 ms 後に読み直してすぐ反映する。壊れている間は今の設定を保つ。`renderer` だけは次の起動から反映する。

| キー | 既定値 | 範囲 | 内容 |
| :--- | :--- | :--- | :--- |
| `debounce_ms` | 200 | 0〜5000 | ホバーの静止判定時間 |
| `scan_timeout_ms` | 0 | 0〜600000 | フォルダー走査の制限時間 (0 なら無制限。v1.0 の既定は 500) |
| `enable_network_drives` | `true` | | `false` ならネットワークドライブ上のフォルダーを走査しない (表示もしない)。ファイルのメタデータ表示は対象外 |
| `cache_ttl_watched_sec` | 600 | 0〜604800 | USN ジャーナルで変更を追跡しているボリュームのキャッシュの TTL |
| `cache_ttl_unwatched_sec` | 60 | 0〜604800 | 追跡していないボリュームのキャッシュの TTL |
| `renderer` | `"dcomp"` | `"dcomp"` / `"gdi"` | 描画方式 (`dcomp` は初期化に失敗したら GDI)。起動引数 `--renderer=` が優先 |

### 2.8 Windows 起動時の自動実行

* `HKCU\Software\Microsoft\Windows\CurrentVersion\Run` の値 `HoverSize` に、実行中の exe のパス (引用符付き) を登録する。管理者権限は不要。
* メニューのチェックは「この exe が登録されているか」を表す。別の場所の exe (別のビルドなど) が登録されている場合はチェックが付かず、選ぶとこの exe で登録し直す。勝手に書き換えることはしない。

### 2.9 バージョン情報

* `res/HoverSize.rc` でアプリアイコン (`res/HoverSize.ico`) と VERSIONINFO (ファイルバージョン・著作権・説明) を埋め込む。
* バージョン番号は CMake の `project(VERSION)` だけで管理し、`version.h` を生成して .rc と「HoverSize について」で共有する (現在 1.1.0.0)。

---

## 3. アーキテクチャ

```
[ 低レベルマウスフック (WH_MOUSE_LL) ]   ← マウスが動いたときだけ呼ばれる (静止中の CPU 使用はゼロ)
               │
               ▼ (200ms 静止デバウンス)
┌───────────────────────────────┐
│     Path Acquisition Engine   │  専用 STA スレッド
│  UIA ElementFromPoint (項目名) │  + IShellWindows ➔ IShellBrowser ➔ IFolderView (現在フォルダー)
└──────────────┬────────────────┘
               │ (フォルダーパス + (VolumeSerial, FileID))
               ▼
┌───────────────────────────────┐      Hit      ┌───────────────────────────────┐
│   Cache Engine (TTL + LRU)    ├──────────────►│        Overlay Renderer       │
└──────────────┬────────────────┘               └───────────────▲───────────────┘
               │ Miss                                           │ 経過 / 完了通知
               ▼                                                │
┌───────────────────────────────┐                               │
│        Scan Engine            ├───────────────────────────────┘
│  ScanPool (常駐スレッドプール)  │  NtQueryDirectoryFileEx + 相対オープン
│  + moodycamel キュー + pmr     │
└───────────────────────────────┘
               ▲
               │ 無効化 (Invalidation)
┌──────────────┴────────────────┐
│    USN Journal Sync Engine    │  ボリュームごとの監視スレッド。使えない環境では TTL のみで鮮度を保つ
└───────────────────────────────┘
```

### 3.1 スレッド構成

| スレッド | 役割 | COM |
| :--- | :--- | :--- |
| UI スレッド | メッセージループ、マウスフック、トレイ、オーバーレイ描画、キャッシュ | 未初期化 |
| パス取得スレッド | UIA / Shell COM 呼び出し | STA (§4.1 参照) |
| 走査スレッド (`ScanPool`) | フォルダーの走査。論理プロセッサー数 (最大 8) を起動時に作り、全走査で共有する。待機中はブロックしていて CPU を使わない。バックグラウンドモード (`THREAD_MODE_BACKGROUND_BEGIN`) で、CPU・I/O・メモリの優先度を下げて動く | 未使用 |

* スレッド間の通知はすべて `PostMessageW` で UI スレッドへ送る。
* 走査の中断は停止要求を出すだけで、UI スレッドは走査スレッドの終了を待たない (走査の状態は `shared_ptr` で、処理中のタスクが使い終わるまで残る)。

---

## 4. モジュール詳細仕様

### 4.1 パス取得エンジン (Path Acquisition Engine)

カーソル下のウィンドウから `GetParent` でトップレベルまで辿ったウィンドウクラス名で場所を判定し (`ClassifySurface`)、場所ごとに項目のパスを求める。

| 場所 | 判定 (ウィンドウクラス) | カーソル下の項目 | 項目のパス |
| :--- | :--- | :--- | :--- |
| エクスプローラーのファイル一覧 | `SHELLDLL_DefView` を含み、トップが `CabinetWClass` | UIA の `ListItem` | Shell COM で得た表示中のフォルダー + 項目名 (下記の処理フロー) |
| エクスプローラーのナビゲーションペイン | `NamespaceTreeControl` を含み、トップが `CabinetWClass` | `INameSpaceTreeControl::HitTest` | `IShellItem` の `SIGDN_FILESYSPATH` (表示名から推測しない) |
| デスクトップ | `SHELLDLL_DefView` を含み、トップが `Progman` / `WorkerW` | UIA の `ListItem` | 自分のデスクトップ → パブリックのデスクトップの順に項目名を探す |
| ファイルダイアログ | `SHELLDLL_DefView` を含み、トップが `#32770` | UIA の `ListItem` | アドレスバーのテキストから得たフォルダー + 項目名 |

* **ナビゲーションペイン**: `INameSpaceTreeControl` は、エクスプローラーの `IShellBrowser` に `QueryService(IID_INameSpaceTreeControl)` すると別のプロセスからでも取得でき、`HitTest` (ツリーのクライアント座標) で項目の `IShellItem` を直接得られる (実測で確認)。
  * 項目の矩形は `GetItemRect` で得る。返る座標がどのウィンドウのクライアント座標かは文書化されておらず、実測ではトップレベルウィンドウだった。実装はツリーから順に上へ辿り、カーソルが矩形の内側に入るウィンドウの座標として画面座標に直す。見つからなければ、カーソルが少しでも動いたら表示を消す。
* **ファイルダイアログ**: ダイアログはアプリのプロセスにあり、`IShellWindows` に含まれない。アドレスバー (`Breadcrumb Parent` の下の `ToolbarWindow32`) のテキストが「アドレス: C:\Users\…」(英語版は「Address: …」) なので、最初の「: 」より後をパスとして使う。テキストは `InternalGetWindowText` で読む (相手のプロセスへメッセージを送らない)。「PC」「ライブラリ」など、フォルダーとして存在しないテキストのときは何も表示しない。
* **デスクトップ**: デスクトップには自分のデスクトップ (`FOLDERID_Desktop`、OneDrive 等のリダイレクト先を含む) とパブリックのデスクトップ (`FOLDERID_PublicDesktop`) の項目が重ねて表示されるので、この順に探す。
* **項目名からパスへの解決** (全場所で共通): 「フォルダー + 項目名」が存在すればそれ → 拡張子を非表示にしている場合として「項目名 + 拡張子 1 つ」→ 自プロセス内で `IShellItem` を列挙して表示名を突き合わせる (desktop.ini による多言語名など)。

以下はエクスプローラーのファイル一覧の処理フロー。UIA で「カーソル下の項目名」を、Shell COM で「表示中のフォルダー」を取得して結合する。`IFolderView` / `IShellFolder` には座標から項目を引く API が無いため、項目の特定には UIA を使う。

* **処理フロー**:
  1. `WindowFromPoint` ➔ `GetAncestor(GA_ROOT)` がエクスプローラー (`CabinetWClass`) であることを確認する。
  2. 親ウィンドウを辿り、`SHELLDLL_DefView` 配下 (ファイル一覧) であることを確認する。同時に `ShellTabWindowClass` (Windows 11 のタブ) を記録する。
  3. `IUIAutomation::ElementFromPointBuildCache` でカーソル下の要素を取得し、`ListItem` まで親を辿って **項目名と矩形** を得る (Name / ControlType / BoundingRectangle をキャッシュ要求で一括取得)。
  4. `IShellWindows` を列挙し、`IWebBrowser2::get_HWND` がトップレベル HWND と一致するエントリを探す。タブがある場合は `IServiceProvider::QueryService(SID_STopLevelBrowser)` ➔ `IShellBrowser::GetWindow` がタブの HWND と一致するものを選ぶ。
  5. `IShellBrowser::QueryActiveShellView` ➔ `IFolderView::GetFolder(IPersistFolder2)` ➔ `GetCurFolder` ➔ `SHGetPathFromIDListEx` で現在フォルダーの物理パスを得る。
  6. 項目の実際のパスを次の順で探す。
     1. 「現在フォルダー + 項目名」が存在すればそれを採用する (フォルダー・ファイルとも)。
     2. 拡張子を非表示にしている場合: 「項目名 + 拡張子 1 つ」(`項目名.*`) に当たるファイルがちょうど 1 つならそれを採用する (`FindFileByStem`)。
     3. desktop.ini による多言語名 (例: 「ドキュメント」) など: 自プロセス内で `IShellItem` を列挙し、表示名が一致する項目がちょうど 1 つならそれを採用する。
  7. フォルダーならキャッシュキー (§4.3) を、ファイルならメタデータ (§2.3) をこのスレッドで取得して UI スレッドへ渡す。
* **COM アパートメント**: STA。`IOleWindow::GetWindow` は `[input_sync]` 呼び出しのため、MTA から呼ぶと `RPC_E_CANTCALLOUT_ININPUTSYNCCALL` で失敗する (実測)。
* **最適化**: 直前に一致した (トップレベル HWND, タブ HWND) の `IShellBrowser` を保持し、`IShellWindows` の列挙を省く。Explorer の再起動などで切断されたら作り直す。
* **タイムアウト**: UIA の接続・トランザクションタイムアウトを 1 秒に設定し、Explorer が応答しないときに固まり続けないようにする。
* **既知の制限**: ファイル拡張子を非表示にしている場合
  * 「foo」というフォルダーと「foo.txt」というファイルが並んでいると、ファイルの上でもフォルダー foo の情報を表示する (手順 6-1 で先にフォルダーが見つかるため)。UIA の項目からは種類を判別できなかった (`ItemType` は空)。
  * 「twin.md」と「twin.txt」のように同じ表示名のファイルが並んでいると、どちらか決められないので何も表示しない。

### 4.2 走査エンジン (Scan Engine)

* **列挙 API**: `NtQueryDirectoryFileEx` を `ntdll.dll` から `GetProcAddress` で実行時に取得して使う。取得できない環境 (Windows 10 1709 より前) では `GetFileInformationByHandleEx` に切り替える (`ScanOptions::use_native_api = false` でも切り替えられる)。
  * 情報クラスは `FileIdExtdDirectoryInformation` (FileID 128bit 付き)。対応しない FS (FAT 等) では `FileFullDirectoryInformation` に切り替える。どちらも `AllocationSize` (ディスク上のサイズ) を含む。
  * 列挙バッファーは 64KB (ネットワークドライブ (SMB) で 1 回に返せる上限)。スレッドごとに 1 つ持つ。
  * 情報クラスの値は `ULONG` で扱う。winternl.h の `FILE_INFORMATION_CLASS` には 1 しか定義が無く、範囲外の値を列挙型へキャストすると未定義動作になるため。
* **ディレクトリのオープン**: ルートだけ `CreateFileW` (`\\?\` 形式のパス) で開き、サブディレクトリは `NtOpenFile` で **親ディレクトリのハンドル + 相対名** (`OBJECT_ATTRIBUTES.RootDirectory`) で開く。フルパス文字列は組み立てない。
  * 列挙で得た名前そのものを使うので、大文字小文字を区別して開く (大文字小文字を区別するフォルダーにも対応)。
  * どちらもバックアップの意図 (`FILE_FLAG_BACKUP_SEMANTICS` / `FILE_OPEN_FOR_BACKUP_INTENT`) を付けて開く。バックアップ特権が有効なら、ACL に関係なく列挙できる (§1.1)。要求するアクセス権は `FILE_LIST_DIRECTORY | SYNCHRONIZE` だけ。
* **並列走査** (`ScanPool`):
  * 常駐スレッドプール + `moodycamel::BlockingConcurrentQueue` (ConcurrentQueue にセマフォを加えたもの)。タスクは「1 つのディレクトリハンドル」。
  * 各スレッドは受け取ったディレクトリを **自分で深さ優先に辿る**。開いたままのハンドルは深さ分だけで済む。
  * 手の空いたスレッドがいて、その走査の並列数に余裕があるときだけ、子ディレクトリを開いてキューへ渡す (ワークシェアリング)。
  * 1 つの走査の並列数の上限はボリュームの種類で決める: HDD (`IOCTL_STORAGE_QUERY_PROPERTY` のシークペナルティあり) は 1、ネットワークドライブは 4、それ以外 (SSD 等) はプールのスレッド数。
  * 走査の終了は「未完了タスク数 (キュー内 + 処理中)」が 0 になったことで判定する。
* **一時メモリ (`std::pmr`)**: 子ディレクトリ名と辿っている途中のスタックは、タスクごとの `std::pmr::unsynchronized_pool_resource` (上流は 16KB のスタック領域から始まる `monotonic_buffer_resource`) に置き、タスクの終了時にまとめて解放する。スレッド間では共有しない (どちらもスレッドセーフではないため)。
  * 子ディレクトリ名は 1 つの `pmr::vector<wchar_t>` に連結し、(開始位置, 長さ) で参照する (名前ごとの確保を避ける)。
* **集計**: 件数・サイズはディレクトリごとにまとめてアトミック変数へ加算する (エントリごとのアトミック操作を避ける)。
* **子フォルダー名**: 走査対象の直下を列挙している間だけ最大 3 個を記録する (以降の走査には影響しない)。
* **キャンセル**: `std::stop_source`。ディレクトリごと、および列挙バッファーごとに停止要求を確認する。アプリ終了時のプールの破棄でも全走査が止まる。
  * **ホバーを外したとき**: 項目から外れる・クリック・スクロール・一時停止で `App::ClearTarget()` が `ScanJob` を破棄し、破棄が停止を要求する (走査スレッドの終了は待たない)。既定では制限時間が無いので、これが長い走査を止める主な経路になる。
  * **返らない I/O の取り消し**: 応答しないネットワークドライブでは、1 回の `CreateFileW` / `NtOpenFile` / `NtQueryDirectoryFileEx` が数十秒返らないことがある。停止要求の確認は I/O の合間でしか行えないので、その間は止まらず、止めた走査がプールのスレッドを占有して次の走査が始まらなくなる。そこで、各走査はタスクを処理中のスレッドのハンドルを記録しておき、停止後は `CancelSynchronousIo` でその同期 I/O を取り消す。
    * 取り消しはスレッドプールのタイマー (`CreateThreadpoolTimer`) で行う。停止要求の直後と、以降は走査が終わるまで 100ms 間隔で繰り返す (I/O に入る直前に取り消すと空振りするため)。
    * 処理中の登録・解除と取り消しは同じロックの中で行うので、別の走査のタスクへ移ったスレッドの I/O は取り消さない。
    * 取り消された I/O の失敗は、アクセスできなかった項目 (「概算」) として扱わない。
    * プールの破棄 (アプリ終了) でも、I/O で止まっているスレッドを取り消してから終了を待つ。
  * 中断応答の KPI はローカルドライブでのみ保証する (ネットワークドライブでは、取り消しの完了がリダイレクターの応答に依存する)。
* **経過通知**: 100ms 間隔で、いずれか 1 つのスレッドが UI スレッドへ通知する (間隔の判定は CAS で行い、重複して通知しない)。
* **制限時間** (`ScanOptions::timeout`): 停止要求を確認する箇所 (ディレクトリごと・列挙バッファーごと) で期限 (`steady_clock`) も確かめ、超えたら `timed_out` を立ててから走査全体に停止を要求する。打ち切りは「中断」ではなく「概算の結果として終了」として扱う (`IsCancelled()` は false、`ScanResult::timed_out` が true)。
  * 期限には上記のタイマーも合わせておき、1 回の I/O が返らないまま期限を過ぎた場合も、タイマーが `timed_out` を立てて停止を要求し、I/O を取り消す。
* **完了の判定** (`ScanResult::is_complete`): 走査が終わり (`IsFinished()`)、かつ停止要求・制限時間・プールの破棄のどれでも止まっていなければ true。`Snapshot()` は完了を先に読むので、完了と読めた値は確定値になる。
* **優先度**: 走査スレッドはバックグラウンドモードで動く。既定の無制限の走査で大きなフォルダーにホバーし続けても、ディスクを使う他のアプリの操作を妨げない。ディスクが空いていれば、走査の速さは通常の優先度と変わらない (ベンチマークで確認)。

### 4.3 キャッシュエンジン (Cache Engine)

* **キー**: `(VolumeSerialNumber, 128bit FileID)` (`GetFileInformationByHandleEx(FileIdInfo)`)。パス文字列の正規化 (大文字小文字・8.3 短縮名・UNC 等) が不要で、USN ジャーナルの FileID とも直接突き合わせられる。
  * FileID を取得できないファイルシステムではキャッシュしない (毎回走査する)。
* **構造**: TTL 付き LRU (`std::list` + `std::unordered_map`)。UI スレッドからのみ使う。
  * 容量: 512 エントリ
  * TTL はエントリごとに決める (§4.4):
    * USN ジャーナルで変更を追跡しているボリューム: **10 分** (変更は通知で無効化される。通知を取りこぼした場合に備えて無期限にはしない)
    * 追跡していない (できない) ボリューム: **60 秒**
  * 時刻は `GetTickCount64()` (32bit tick は 49.7 日で一周するため使わない)。エントリには期限 (`expire_tick`) を持たせる
* **登録条件** (`IsCacheable()`。`Store()` は条件を満たさない結果を保存せず false を返す):
  * 最後まで走査した結果 (`is_complete`) を確定値として登録する。アクセス拒否による「概算」の結果も登録する (再走査しても変わらないため)。
  * 制限時間で打ち切った概算 (`timed_out`) も登録する (大きなフォルダーにホバーするたびに走査し直さないため)。
  * 停止要求 (ホバーを外した等) で中断した途中の結果は登録しない。次のホバーで最初から走査し直す。
  * 走査中に中身が変わった (無効化の通知を受けた) 走査の結果は、アプリ側で登録しない。
* **無効化**: `Invalidate(key)` (1 エントリ)、`InvalidateVolume(serial)` (ボリューム上の全エントリ)、`PurgeExpired()` (期限切れの全エントリ)。
* **検索 (`Find`)**: キャッシュ内の結果を指す `const ScanResult*` を返し、コピーしない (無ければ `nullptr`)。ポインターは次にキャッシュを変更する操作までしか有効でないので、表示に使うアプリ側でホバー 1 回につき 1 回だけコピーする (表示中に無効化・追い出しされても表示を保つため)。
  * VTune の Hotspots で、以前の値渡しではヒット時のコストの半分以上が子フォルダー名 (`vector<wstring>`) のコピーと `malloc` だったため変更した (47.2 ns → 17.8 ns。変更後は `malloc` が Hotspots から消えた)。

```cpp
struct CacheKey
{
  uint64_t volume_serial;
  std::array<uint8_t, 16> file_id;
};

struct FolderNode
{
  ScanResult stats;      // total_bytes, allocated_bytes, file_count, folder_count, child_folder_names, is_partial, timed_out, is_complete
  uint64_t expire_tick;  // この GetTickCount64() を過ぎたら期限切れ
};
```

### 4.4 USN ジャーナル同期エンジン (Cache Invalidation Engine)

USN ジャーナルの用途は **キャッシュの無効化 (Invalidation) のみ** とする。USN レコードにはファイルサイズが含まれず、差分 (Δ) を計算するには全ファイルの旧サイズを保持する必要があり、メモリ目標と両立しないため。無効化したフォルダーは、次にホバーしたときに走査し直す。

* **権限 (実測で確認)**: 通常権限 (Medium IL) で次のことができる。
  * ボリューム自体 (`\\.\C:`) はシステムドライブでは開けない (アクセス拒否)。代わりに **ボリュームのルートディレクトリ** を `FILE_READ_ATTRIBUTES` で開く。
  * `FSCTL_QUERY_USN_JOURNAL` (ルートディレクトリのハンドルで可)。
  * `FSCTL_READ_USN_JOURNAL` はアクセス拒否。**`FSCTL_READ_UNPRIVILEGED_USN_JOURNAL`** (Windows 10 1709 以降) なら読める。ただしレコードの **ファイル名は空** になる (FileID と親の FileID は入っている)。
  * `OpenFileById` + `FSCTL_READ_FILE_USN_DATA` で、FileID からフォルダーを開いて親の FileID を得られる (1 段あたり約 0.03 ms)。
* **構成**: ボリュームごとに監視スレッドを 1 つ持つ (`UsnMonitor` / `VolumeWatcher`)。キャッシュキーを持つフォルダーの走査を始めるときに、そのボリュームの監視を始める。
* **待機**: `BytesToWaitFor = 1` の読み取りで変更が来るまでブロックし、ポーリングしない (変更が無い間の CPU 使用はゼロ)。
  * 非特権の読み取りで変更を待つ読み取りを **オーバーラップ I/O で行うと `ERROR_INVALID_USER_BUFFER` (1784) で失敗する** (実測)。同期 I/O ならブロックできるので、同期 I/O で待ち、停止時は `CancelSynchronousIo` で取り消す (取り消しの直後に次の読み取りへ入る競合に備え、スレッドが終わるまで繰り返す)。
  * 変更を受け取ったら処理した後 1 秒待ってから次を読む。短時間の大量の変更は次の読み取りでまとめて受け取る。
* **対象の変更**: `FILE_CREATE` / `FILE_DELETE` / `DATA_EXTEND` / `DATA_TRUNCATION` / `RENAME_OLD_NAME` / `RENAME_NEW_NAME` / `COMPRESSION_CHANGE` / `STREAM_CHANGE` / `REPARSE_POINT_CHANGE`。
  * `ReturnOnlyOnClose` は使わない (名前変更の旧名側のレコードにしか、移動元の親フォルダーが載らないため)。
* **無効化の範囲**:
  * 変更のあった項目の **親フォルダーから、ボリュームのルートまでのすべての祖先**。親は `FSCTL_READ_FILE_USN_DATA` で FileID のまま辿る (パス文字列を使わないので、途中のフォルダーの名前変更・移動の影響を受けない)。
  * フォルダー自身の削除・名前変更 (移動) では、そのフォルダー自身も無効にする。移動では移動元・移動先の両方の祖先を無効にする。
  * 「FileID → 親の FileID」の対応表 (最大 16,384 件) を持ち、2 回目以降の辿りを速くする。親が変わる変更 (名前変更・削除) を受けたフォルダーは対応表から消す。
  * USN レコード v2 (64bit FileReferenceNumber) は 128bit FileID の下位 64bit として扱う (NTFS では `FILE_ID_INFO` の値と一致する)。v3 (ReFS 等) はそのまま使う。
* **TTL との関係**: 走査を始めた時点で追跡が有効だったボリュームの結果だけ長い TTL (10 分) で登録する。最初の走査と同時に監視を始めた場合は、走査の途中から追跡が始まるので短い TTL (60 秒) になる。
* **監視の停止**: 60 秒ごとに期限切れのキャッシュを消し、キャッシュの無くなったボリュームの監視をやめる (追跡する意味が無いため)。監視中のボリュームが無くなったらこのタイマーも止める。
* **フォールバック**: 次の場合は USN を使わず、TTL (60 秒) のみで鮮度を保つ (`VolumeWatchState::kUnsupported`)。
  * ネットワークドライブ (UNC パス・`DRIVE_REMOTE`)
  * USN ジャーナルが無いファイルシステム (FAT32 / exFAT)、ジャーナルが無効な NTFS
  * 非特権の読み取りができない (Windows 10 1709 より前など)
  * ルートディレクトリのボリュームシリアル番号が、キャッシュキーのものと一致しない
* **記録の欠落**: ジャーナルの一周・作り直しなどで読み取りに失敗したら、どこが変わったか分からないので **そのボリュームのキャッシュをすべて無効にし**、最新の位置から追跡を続ける。3 回続けて失敗したら追跡をあきらめる (フォールバック)。
* **表示中のフォルダー**: 走査中に中身が変わった場合、その結果はキャッシュしない (表示はする)。表示中の値を自動で走査し直すことはしない (中身が頻繁に変わるフォルダーで走査が止まらなくなるのを避けるため)。

### 4.5 オーバーレイ描画 (Overlay Renderer)

* **共通**:
  * `WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE` の枠なしウィンドウ。マウス操作はすべて下のウィンドウへ透過する。
  * **イベント駆動 (オンデマンド描画)**: 内容が変わったとき (表示開始・走査の経過・完了) だけ描画する。常時のフレームループは持たない。
  * フォントはシステムの UI フォント (`SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS)`)。
  * 表示のたびに `SetWindowPos(HWND_TOPMOST)` で最前面へ出し直す (Explorer のツールチップなど、他の最前面ウィンドウより手前に出すため)。
  * 表示内容・配色・配置は 2 つの描画方式で共有する (`ui/overlay_style`)。
* **DirectComposition 版 (既定)**: DirectComposition + Direct2D + DirectWrite。アンチエイリアスの角丸、1 物理ピクセルの枠、ドロップシャドウ (`CLSID_D2D1Shadow`)。
  * ウィンドウには `WS_EX_NOREDIRECTIONBITMAP` を付け、GDI のリダイレクトサーフェスを作らない。
  * D3D デバイスは **WARP (ソフトウェアラスタライザー)** を使う。GPU ドライバーを読み込むと常駐メモリが大きく増えるため (§5 の実測参照)。ツールチップ程度の大きさなら CPU 描画で十分速く (実測 0.8〜2.1 ms)、画面への合成は DWM が GPU で行う。
  * 非表示が 10 秒続いたら D3D / D2D / DComp のデバイスを解放し、次の表示で作り直す。
  * レイアウトは DIP で行い、`ID2D1DeviceContext::SetDpi` で表示先モニターの DPI に拡縮する。背景が透明なサーフェスなので文字はグレースケールのアンチエイリアス。
* **GDI 版 (フォールバック)**: GDI + `UpdateLayeredWindow` (32bit DIB、角丸、1px 枠、影なし)。DirectComposition の初期化に失敗した環境で使う。
* **切り替え**: `config.json` の `renderer`、または起動引数 `--renderer=dcomp` / `--renderer=gdi` (起動引数が優先)。`dcomp` は DirectComposition を試し、失敗したら GDI にする。

### 4.6 標準ツールチップの抑制 (Tooltip Suppression)

HoverSize の表示中、同じ項目にエクスプローラー標準の情報ヒントが重なって出る二重表示を防ぐ。

* **対象**: HoverSize が表示している項目のエクスプローラーウィンドウ (トップレベルの `CabinetWClass`) が所有する `tooltips_class32` ウィンドウ (`GetWindow(GW_OWNER)` で判定)。
* **方式**: ツールチップの **表示状態には触れず、位置だけ画面外 (-32000, -32000) へ移す**。
  * 表示開始時に `EnumWindows` で表示中のものを探して移す (HoverSize より先に出ていた場合)。
  * 表示中だけ `SetWinEventHook(EVENT_OBJECT_SHOW)` を対象プロセスに限定して張り、新たに表示されたものを移す。非表示になったらフックを外す (非表示中はイベントを一切受け取らない)。
  * `SetWindowPos(SWP_ASYNCWINDOWPOS)` で非同期に動かす。Explorer が応答しなくても UI スレッドは待たない。
  * 次に表示されるときは Explorer 自身が位置を設定し直すので、位置を元に戻す処理は要らない。
  * HoverSize を消すとき (フックを外すとき) に、画面外で表示されたままのものだけ `TTM_POP` で閉じる。残しておくと、次の項目へ移ったときに Explorer が画面外のまま使い続け、標準ツールチップが出ないことがあった (実測 3 回中 1 回。閉じるようにしてからは 6 回中 0 回)。この時点ではフェードインが終わっているので、閉じても残像は出ない。
* **実測で分かった注意点 (採用しなかった方式)**:
  * `ShowWindow(SW_HIDE)` で直接隠す: ツールチップ自身の表示状態と食い違い、以降ファイルなどにカーソルを移しても標準ツールチップが出なくなった。
  * `TTM_POP` で閉じる: フェードイン途中で閉じると、ウィンドウは非表示なのに半透明の残像が画面に残ることがあった (エクスプローラーのフォルダーウィンドウが別プロセスで開かれている状態で再現)。
  * `TTM_ACTIVATE(FALSE)` で無効化し、終了時に `TRUE` で戻す: 戻した後もそのウィンドウでは標準ツールチップが出なくなった。
* **制限**: 移すのは表示された後なので、標準ツールチップが一瞬 (フェードイン開始直後) 見える場合がある。Explorer にコードを注入しない限り、表示前に止めることはできない。

---

## 5. 非機能要件 & ベンチマーク KPI

| 測定項目 | 目標値 | 限界許容値 | 測定条件 |
| :--- | :--- | :--- | :--- |
| **パス取得時間** | **< 10 ms** | 30 ms | デバウンス後、解決スレッドが要求を受けてから結果を返すまで |
| **キャッシュヒット時描画** | **< 2 ms** | 5 ms | 描画関数の開始から DComp の Commit (GDI 版は `UpdateLayeredWindow`) 完了まで (DWM の画面反映は含まない) |
| **初回 10 万ファイル走査** | **< 50 ms** | 150 ms | NVMe SSD・ファイルシステムキャッシュがウォームな状態 |
| **スキャン中断応答速度** | **< 1 ms** | 3 ms | ローカルドライブのみ (§4.2) |
| **常駐時 CPU 使用率 (Idle)** | **0.00 %** | 0.05 % | マウス静止中・走査なし |
| **常駐時 RAM 使用量** | **< 20 MB** | 25 MB | プライベートバイト (共有 DLL を含むワーキングセットではない) |

* コールドキャッシュ (再起動直後) や HDD ではディスク I/O が律速となるため、走査時間の KPI の対象外とする。

### 5.1 実測値 (2026-10-31、Release ビルド、20 論理プロセッサー / NVMe SSD)

走査 (`hoversize_bench`、ウォームキャッシュ、3 回の中央値):

| 対象 | Phase 1 (単一スレッド) | Win32・単一スレッド | Native・単一スレッド | **Native・並列 (8 スレッド)** |
| :--- | ---: | ---: | ---: | ---: |
| テスト用ツリー 1 万ファイル | 5.51 ms | 5.23 ms | 5.10 ms | **2.04 ms** |
| テスト用ツリー 10 万ファイル (1,100 フォルダー) | 58.9 ms | 56.1 ms | 55.9 ms | **13.8 ms** |
| `C:\Program Files` (43 万ファイル / 7.1 万フォルダー) | 2,873 ms | 2,691 ms | 2,673 ms | **646 ms** |

* 単一スレッドどうしでは `NtQueryDirectoryFileEx` と `GetFileInformationByHandleEx` の差はほぼ無い (後者も内部で同じシステムコールを使うため)。速度向上は並列化によるもの。

キャッシュ (`hoversize_bench`):

| 操作 | 時間 |
| :--- | ---: |
| 検索 (ヒット、512 エントリ) | 17.8 ns (結果をコピーしていたときは 47.2 ns) |
| 検索 (ミス) | 10 ns |
| 追加 (LRU の追い出しあり) | 127 ns |
| `QueryCacheKey` (FileID の取得) | 15.6 µs |
| `QueryFileInfo` (ファイルのメタデータ取得、KPI < 1 ms) | 34 µs |

描画とメモリ (実機のエクスプローラーでホバー):

| 描画方式 | 描画時間 | プライベートバイト (表示中) | プライベートバイト (待機中) |
| :--- | ---: | ---: | ---: |
| **DirectComposition + WARP (既定)** | 初回 6.1 ms / 以降 0.8〜2.1 ms | 17.3〜18.9 MB | 4.4〜4.7 MB |
| DirectComposition + GPU (不採用) | ─ | 65 MB | 21 MB (デバイス解放後) / 54 MB (解放前) |
| GDI (フォールバック) | ─ | 4.9〜5.4 MB | 3.1 MB |

* 表示中の値は、表示中のデバイス・サーフェスを含む。待機中は 10 秒後にデバイスを解放した後の値。
* 走査スレッド 8 本を含む。

USN ジャーナルによる無効化 (Phase 3):

| 項目 | 実測 |
| :--- | :--- |
| 変更から無効化の通知まで | 約 1 秒 (まとめて処理する間隔) |
| 祖先を 1 段辿る (`OpenFileById` + `FSCTL_READ_FILE_USN_DATA`) | 約 0.03 ms |
| C: を監視中の CPU 使用 (30 秒、バックグラウンドの変更あり) | 全スレッドで 1 tick (15.6 ms) 以下 |
| C: を監視中のプライベートバイト | 17.7 MB (DirectComposition 表示後) |

---

### 5.2 品質保証とプロファイリング

| 仕組み | 構成 | 内容 |
| :--- | :--- | :--- |
| 警告をエラーにする | `HOVERSIZE_WARNINGS_AS_ERRORS=ON` (CI) | 自前のターゲットにだけ `/WX` を付ける (外部ライブラリの警告では失敗しない) |
| メモリリーク検出 | Debug (ASan なし) | `tests/test_main.cpp`。テストの実行前にデバッグヒープのチェックポイントを取り、実行後に「チェックポイント以降に確保されてまだ生きているブロック」を `_CrtMemDumpAllObjectsSince` で数える。1 つでもあれば終了コード 1 |
| AddressSanitizer | `HOVERSIZE_ENABLE_ASAN=ON` (Debug) | `/fsanitize=address`。範囲外アクセス・解放後の使用などで即座に終了コード 1 |
| プロファイリング | Release | `/Zi` + リンク時 `/DEBUG:FULL` で PDB を出す。`/OPT:REF` `/OPT:ICF` を明示して最適化を保つ。`/PDBALTPATH:%_PDB%` で exe に記録する PDB のパスをファイル名だけにする (ビルド環境の絶対パスを残さない) |

リーク検出の実装で分かったこと (実測):

* **ヒープの合計サイズの増減では判定できない**: テストの実行中に、実行前から確保されていたメモリ (Catch2 の静的初期化で確保したもの) が解放されると相殺され、1 バイトのリークを見逃した。チェックポイント以降に確保されたブロックを 1 つずつ数える方式にした。
* **Catch2 のメッセージ保持領域がリークに見える**: Catch2 は CAPTURE 等のメッセージを関数内 static の変数に持ち、プロセスの終了まで解放しない (Debug の STL は vector ごとに 16 バイトの管理領域も確保する)。`CATCH_CONFIG_THREAD_SAFE_ASSERTIONS` で thread_local にし、テストを別スレッドで実行してスレッドの終了後に確認する。
* **テストの中で static に持つ資源もリークに見える**: 走査のテストで共有していた static な `ScanPool` (250 KB) が検出されたので、テストごとに作って破棄するようにした。
* **ASan ビルドではリーク検出が働かない**: ASan が確保をデバッグヒープから置き換えるため、わざと 1 バイト漏らしても検出されなかった (MSVC の ASan は LeakSanitizer に対応していない)。CI では Debug と Debug + ASan を別の構成にしている。
* `/fsanitize=address` は外部ライブラリを含む全ターゲットに付ける (STL のアノテーションがオブジェクト間で揃わないとリンクエラー LNK2038 になるため)。`/RTC1` と `/INCREMENTAL` は ASan と併用できないので外す。

## 6. プロジェクトディレクトリ構成

```
HoverSize/
├── .clangd
├── .editorconfig
├── .gitattributes
├── .gitignore
├── CMakeLists.txt
├── LICENSE
├── README.md
├── .github/
│   └── workflows/ci.yml          # Windows (MSVC) で Debug (リーク検出) / Debug + ASan / Release をビルドしてテスト (警告はエラー)
├── docs/
│   ├── DEVELOPMENT.md            # ビルド・テスト・ベンチマーク・ASan・プロファイリング・CI
│   ├── PLAN-v1.1.0.md            # v1.1.0 (ストリーミング走査・バックアップ特権) の開発計画
│   ├── SPECIFICATION.md
│   └── images/icon.png           # README 用のアイコン (res/HoverSize.ico の 128px)
├── include/
│   ├── app.hpp                   # 常駐アプリ本体 (フック・トレイ・状態管理)
│   ├── core/
│   │   ├── cache_manager.hpp     # CacheKey / TTL + LRU キャッシュ
│   │   ├── file_info.hpp         # 単一ファイルのメタデータ取得・拡張子を隠した表示名からの解決
│   │   ├── hover_surface.hpp     # 場所の判定 (ファイル一覧・ナビゲーションペイン・デスクトップ・ダイアログ)
│   │   ├── path_fetcher.hpp      # UIA + Shell COM によるパス取得
│   │   ├── path_util.hpp         # \\?\ 変換・パス結合・比較
│   │   ├── privilege.hpp         # トークンの特権の有効化 (バックアップ特権)
│   │   ├── scanner.hpp           # ScanPool (スレッドプール) / ScanJob (非同期走査・制限時間)
│   │   ├── settings.hpp          # config.json の読み書き・変更の監視
│   │   ├── startup.hpp           # Windows 起動時の自動実行 (レジストリの Run キー)
│   │   └── usn_monitor.hpp       # USN ジャーナルによるキャッシュ無効化
│   └── ui/
│       ├── overlay.hpp           # Overlay インターフェースと生成関数
│       ├── overlay_style.hpp     # 表示内容・配色・配置 (描画方式で共有)
│       └── tooltip_suppressor.hpp # エクスプローラー標準ツールチップの抑制
├── res/
│   ├── HoverSize.manifest        # asInvoker / Per-Monitor V2 / longPathAware
│   ├── HoverSize.rc              # アイコン・VERSIONINFO (UTF-8)
│   ├── HoverSize.ico             # アプリアイコン (exe・トレイ)
│   ├── resource.h                # リソース ID
│   └── version.h.in              # project(VERSION) から version.h を生成する
├── src/
│   ├── main.cpp                  # エントリーポイント・多重起動防止・起動引数
│   ├── app.cpp
│   ├── core/
│   │   ├── cache_manager.cpp
│   │   ├── file_info.cpp
│   │   ├── nt_api.hpp / .cpp     # ntdll の Native API の宣言と実行時取得 (core 内部専用)
│   │   ├── path_fetcher.cpp
│   │   ├── privilege.cpp
│   │   ├── scanner.cpp
│   │   ├── settings.cpp
│   │   ├── startup.cpp
│   │   └── usn_monitor.cpp
│   └── ui/
│       ├── overlay.cpp           # 描画方式の選択とフォールバック
│       ├── overlay_factories.hpp # 描画方式ごとの生成関数 (ui 内部専用)
│       ├── overlay_style.cpp
│       ├── dcomp_overlay.cpp     # DirectComposition + Direct2D (既定)
│       ├── gdi_overlay.cpp       # GDI + UpdateLayeredWindow (フォールバック)
│       └── tooltip_suppressor.cpp
├── tests/                        # Catch2 (HOVERSIZE_BUILD_TESTS=ON)
│   ├── file_tree.hpp             # テスト・ベンチマーク用のファイルツリー作成
│   ├── test_main.cpp             # テストのエントリーポイント (Debug でメモリリークを検出する)
│   ├── test_cache_manager.cpp
│   ├── test_file_info.cpp
│   ├── test_hover_surface.cpp    # 場所の判定・アドレスバーの解析・複数フォルダーからの解決
│   ├── test_path_util.cpp
│   ├── test_privilege.cpp        # 特権の有効化・無効化、ACL で拒否したフォルダーの走査 (特権の有無で分岐)
│   ├── test_scanner.cpp          # 列挙 API × 並列数の全組み合わせ・制限時間・返らない I/O の取り消し・走査中 → 完了の推移
│   ├── test_settings.cpp         # 既定値・不正な値・壊れた JSON・新規作成
│   ├── test_startup.cpp          # 自動実行の登録 / 解除 (テスト用のレジストリキーで行う)
│   └── test_usn_monitor.cpp      # 変更の検知・祖先の無効化・移動・フォールバック
└── bench/                        # Google Benchmark (HOVERSIZE_BUILD_BENCHMARKS=ON)
    ├── bench_cache.cpp
    ├── bench_file_info.cpp
    └── bench_scanner.cpp         # 環境変数 HOVERSIZE_BENCH_DIR で任意のフォルダーも計測
```

* 外部ライブラリは `FetchContent` でビルドディレクトリ (`_deps/`) に取得するので、リポジトリには含めない。
* CMake のターゲット: `hoversize_core` (走査・キャッシュ・パス取得の静的ライブラリ) / `HoverSize` (アプリ本体) / `hoversize_tests` / `hoversize_bench`。

---

## 7. 段階的実装ロードマップ

### Phase 1: MVP ✅
* [x] CMake プロジェクトと C++23 (MSVC) ビルド環境の構築
* [x] UIA + Shell COM によるホバー中フォルダーのパス取得 (Windows 11 タブ対応)
* [x] `std::jthread` + `FindFirstFileExW` による非同期走査と途中経過の表示
* [x] `(VolumeSerial, FileID)` キーの TTL 付き LRU キャッシュ
* [x] GDI + `UpdateLayeredWindow` による簡易ツールチップ (ライト / ダーク、Per-Monitor DPI)
* [x] タスクトレイアイコンと終了メニュー、多重起動防止

### Phase 2: UI 改善 & Performance ✅
* [x] エクスプローラー標準ツールチップの抑制 (画面外への移動) と、HoverSize の最前面表示
* [x] 直下の子フォルダー名 (最大 3 個) の表示
* [x] ディスク上のサイズ (`AllocationSize`) の取得と「サイズ: X (ディスク上 Y)」表記
* [x] `bench/` (Google Benchmark) による KPI 計測と `tests/` (Catch2) の整備
* [x] `NtQueryDirectoryFileEx` Native API 走査 (動的ロード + `GetFileInformationByHandleEx` フォールバック)
* [x] スレッドプール + `moodycamel::BlockingConcurrentQueue` による並列走査 (HDD / ネットワーク判定で並列数を調整)
* [x] タスクごとの `std::pmr` 領域と、親ハンドル相対オープンによる文字列アロケーション削減
* [x] DirectComposition / Direct2D 描画への移行 (WARP、オンデマンド描画、非表示時のリソース解放、GDI フォールバック)
* キャッシュのキーを FileID にしたため、xxHash (パスハッシュ) は使わないことにした

### Phase 2.5: ファイルのホバー ✅
* [x] ファイルにホバーしたときのメタデータ表示 (サイズ・ディスク上のサイズ・更新日時・種類)
* [x] 拡張子を非表示にしている場合の表示名からの解決

### Phase 3: Real-Time Sync ✅
* [x] USN ジャーナル監視によるキャッシュ無効化 (非特権の読み取り、FileID で祖先を辿る、フォールバック)
* [x] 追跡中のボリュームは長い TTL、追跡できないボリュームは短い TTL
* [x] clang-tidy (`.clangd` と同じチェック) の診断ゼロ
* [x] 大規模ディレクトリの走査タイムアウトと「概算」表示 (`+` と状態行、概算もキャッシュ)
* [x] 返らない I/O (応答しないネットワークドライブ等) の取り消しと、走査スレッドのバックグラウンド優先度

### Phase 4: 使い勝手
* [x] 設定ファイル (`config.json`: デバウンス時間・タイムアウト・ネットワークドライブ・TTL・描画方式、変更の自動反映)
* [x] タスクトレイメニューの拡充 (バージョン情報・設定ファイルを開く・自動実行・一時停止 / 再開・終了)
* [x] Windows 起動時の自動実行 (HKCU の Run キー)
* [x] アプリアイコンとバージョン情報リソース (v1.0.0.0)
* [x] エクスプローラーのナビゲーションペイン・デスクトップ・ファイルダイアログへの対応 (ダイアログのナビゲーションペインは対象外)
* [x] GitHub Actions による CI (Debug / Release、警告をエラーにする `HOVERSIZE_WARNINGS_AS_ERRORS`)
* [x] メモリ検査: CRT デバッグヒープによるリーク検出 (Debug)、AddressSanitizer (`HOVERSIZE_ENABLE_ASAN`)、CI で両方を実行
* [x] Release ビルドでの PDB 出力 (Intel VTune Profiler の行単位の Hotspots 解析用)

### Phase 5: プログレッシブストリーミング走査 (v1.1.0)
* [x] 既定の制限時間を無制限にし、走査中は `…` 付きで数え上げ、完了で確定値 (`is_complete`) にする
* [x] 中断した途中の結果はキャッシュしない (`IsCacheable()`)
* [x] 管理者として実行されたときのバックアップ特権 (`SeBackupPrivilege`) の有効化 (best-effort)
* [ ] 管理者として実行したときのパス取得 (`IShellWindows`) の実機確認
