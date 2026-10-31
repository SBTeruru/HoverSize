# HoverSize (v1.0) - Technical Specification Document

Windows エクスプローラー上でフォルダーにカーソルを合わせると、配下の合計サイズ・ファイル数・フォルダー数を非同期に集計し、カーソル付近にツールチップとして表示する C++23 ネイティブ常駐ユーティリティ。

---

## 1. プロジェクト概要

* **プロジェクト名**: HoverSize
* **開発言語**: C++23 (CMake の `CMAKE_CXX_STANDARD 23` で指定。MSVC では `/std:c++latest` になる)
* **ビルドシステム**: CMake 3.25+ / Ninja
* **対象コンパイラ**: MSVC (`cl.exe`) のみ (Visual Studio 2022 / 2026)
* **対象 OS**: Windows 10 1709 (Fall Creators Update) 以降 / Windows 11 (x64)
* **実行権限**: 通常権限 (`asInvoker`)。管理者権限は要求しない
* **主要 API**: Win32 API, UI Automation, Shell COM API, NT Native API (`ntdll.dll`, Phase 2 以降), GDI (Phase 1) / DirectComposition + Direct2D (Phase 2 以降)

### 1.1 権限モデルの決定理由

管理者権限で動かすと、通常権限 (Medium IL) の Explorer に対して `IShellWindows` などの Shell COM を操作できなくなる。パス取得を優先し、常に `asInvoker` で動作させる。管理者権限が前提の機能 (USN ジャーナルの読み取りなど) は「使えれば使う」扱いとし、使えなければ安全にフォールバックする。

---

## 2. 機能要件

### 2.1 対象範囲

| 対象 | Phase 1 | 備考 |
| :--- | :---: | :--- |
| エクスプローラーのファイル一覧 (`SHELLDLL_DefView` 配下) | ✅ | 全表示モード (詳細・一覧・アイコン等) |
| Windows 11 のタブ付きエクスプローラー | ✅ | アクティブタブを `ShellTabWindowClass` で照合 |
| ナビゲーションペイン (ツリー) | ❌ | 将来検討 |
| デスクトップ | ❌ | `IShellWindows` に通常含まれないため将来検討 |
| ファイルを開く / 保存ダイアログ | ❌ | 将来検討 |

* **対象アイテム**: ファイルシステム上のフォルダーのみ。ファイル・ZIP・「PC」「ライブラリ」「ホーム」「ごみ箱」などファイルシステム外の項目では何も表示しない。
* **ドライブ**: ファイル一覧に表示されたフォルダーであれば、ネットワークドライブ・リムーバブルドライブも対象。

### 2.2 表示内容

```
┌──────────────────────────────────────────┐
│ フォルダー名 (太字)                         │
│ サイズ: 4.70 GB (ディスク上 4.77 GB)         │
│ 子フォルダー: folder1, folder2, folder3...  │  ← 直下に子フォルダーがあるときのみ
│ ファイル 1,234  /  フォルダー 56             │
│ 走査中… / 一部の項目にアクセスできませんでした   │  ← 状態があるときのみ
└──────────────────────────────────────────┘
```

* **サイズ**: 論理サイズ (`EndOfFile`、ファイルの実データサイズの合計)。
* **ディスク上**: 割り当てサイズ (`AllocationSize`) の合計。エクスプローラーのプロパティの「ディスク上のサイズ」に相当する。
  * MFT に収まる小さなファイル・OneDrive のオンライン専用ファイルは 0 になる (エクスプローラーと同じ)。
  * NTFS 圧縮・スパースファイルでは、エクスプローラーのプロパティと一致しない場合がある (ディレクトリエントリの値を使うため)。
* **子フォルダー**: 直下の子フォルダー名を、列挙で見つかった順に最大 3 個表示する。4 個以上あれば末尾に `...` を付ける。1 つの名前は 24 文字までに切り詰める (`…`)。直下の列挙が終わった時点 (走査の最初) で表示される。
* **単位**: エクスプローラーと同じ 1024 単位・有効数字 3 桁・端数切り捨て (`バイト` / `KB` / `MB` / `GB` / `TB` / `PB`)。
* **走査中**: 途中経過を 100ms 間隔で更新し「走査中…」を表示する。
* **概算**: アクセス拒否などで読めない項目があった場合は「一部の項目にアクセスできませんでした」を表示する。
* **配色**: Windows のアプリモード (ライト / ダーク) に追従する。
* **表示位置**: 標準のツールチップと同じくカーソルの右下 (カーソル位置から x+16, y+16、96 DPI 基準で DPI に合わせて拡縮)。下に収まらなければカーソルの上に出す。作業領域からはみ出さないよう調整する。
* **標準ツールチップとの関係**: HoverSize の表示中は、エクスプローラー標準のツールチップ (情報ヒント) を非表示にして二重表示を防ぐ (§4.6)。HoverSize が表示されない項目 (ファイルなど) では標準ツールチップがそのまま出る。
* **DPI**: Per-Monitor V2。表示先モニターの DPI に合わせてフォント・余白を拡縮する。

### 2.3 集計ルール

* **ジャンクション / シンボリックリンク (reparse point のディレクトリ)**: フォルダー数には数えるが、中は辿らない (二重計上・循環を防ぐ)。
* **ハードリンク**: リンクごとに数える (重複排除はしない)。
* **代替データストリーム (ADS)**: 数えない。
* **アクセス拒否のフォルダー**: スキップし、結果を「概算」とする。

### 2.4 ホバーの挙動

1. マウスが **200ms 静止**したらパス取得を開始する (移動中は何もしない)。
2. カーソルが **項目の矩形 (UIA の BoundingRectangle) の外へ出た**ら、表示を消して走査を打ち切る。
3. クリック・ホイール操作でも表示を消す (フォルダーを開く・スクロールでカーソル下の項目が変わるため)。
4. 同じ項目の上で止まり直した場合は、パス取得を省略する。

### 2.5 常駐 UI

* タスクトレイにアイコンを表示し、右クリックメニューから終了できる。
* Explorer の再起動 (`TaskbarCreated`) 後にトレイアイコンを登録し直す。
* 多重起動を防ぐ (セッション内の名前付きミューテックス)。
* 設定画面・自動起動の登録は将来検討 (Phase 4)。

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
│  (std::jthread + stop_token)  │
└───────────────────────────────┘
               ▲
               │ 無効化 (Invalidation)
┌──────────────┴────────────────┐
│    USN Journal Sync Engine    │  Phase 3。使えない環境では TTL のみで鮮度を保つ
└───────────────────────────────┘
```

### 3.1 スレッド構成

| スレッド | 役割 | COM |
| :--- | :--- | :--- |
| UI スレッド | メッセージループ、マウスフック、トレイ、オーバーレイ描画、キャッシュ | 未初期化 |
| パス取得スレッド | UIA / Shell COM 呼び出し | STA (§4.1 参照) |
| 走査スレッド | フォルダーの走査 (Phase 1: 1 ジョブ 1 スレッド / Phase 2: スレッドプール) | 未使用 |

* スレッド間の通知はすべて `PostMessageW` で UI スレッドへ送る。
* 中断した走査スレッドは UI スレッドで join を待たず、「終了待ちリスト」へ移して終了してから破棄する。

---

## 4. モジュール詳細仕様

### 4.1 パス取得エンジン (Path Acquisition Engine)

UIA で「カーソル下の項目名」を、Shell COM で「表示中のフォルダー」を取得して結合する。`IFolderView` / `IShellFolder` には座標から項目を引く API が無いため、項目の特定には UIA を使う。

* **処理フロー**:
  1. `WindowFromPoint` ➔ `GetAncestor(GA_ROOT)` がエクスプローラー (`CabinetWClass`) であることを確認する。
  2. 親ウィンドウを辿り、`SHELLDLL_DefView` 配下 (ファイル一覧) であることを確認する。同時に `ShellTabWindowClass` (Windows 11 のタブ) を記録する。
  3. `IUIAutomation::ElementFromPointBuildCache` でカーソル下の要素を取得し、`ListItem` まで親を辿って **項目名と矩形** を得る (Name / ControlType / BoundingRectangle をキャッシュ要求で一括取得)。
  4. `IShellWindows` を列挙し、`IWebBrowser2::get_HWND` がトップレベル HWND と一致するエントリを探す。タブがある場合は `IServiceProvider::QueryService(SID_STopLevelBrowser)` ➔ `IShellBrowser::GetWindow` がタブの HWND と一致するものを選ぶ。
  5. `IShellBrowser::QueryActiveShellView` ➔ `IFolderView::GetFolder(IPersistFolder2)` ➔ `GetCurFolder` ➔ `SHGetPathFromIDListEx` で現在フォルダーの物理パスを得る。
  6. 「現在フォルダー + 項目名」がディレクトリならそれを採用する。そうでなければ (desktop.ini による多言語名など)、自プロセス内で `IShellItem` を列挙して表示名を突き合わせる。
* **COM アパートメント**: STA。`IOleWindow::GetWindow` は `[input_sync]` 呼び出しのため、MTA から呼ぶと `RPC_E_CANTCALLOUT_ININPUTSYNCCALL` で失敗する (実測)。
* **最適化**: 直前に一致した (トップレベル HWND, タブ HWND) の `IShellBrowser` を保持し、`IShellWindows` の列挙を省く。Explorer の再起動などで切断されたら作り直す。
* **タイムアウト**: UIA の接続・トランザクションタイムアウトを 1 秒に設定し、Explorer が応答しないときに固まり続けないようにする。
* **既知の制限**: ファイル拡張子を非表示にしている場合、「foo」というフォルダーと「foo.txt」というファイルが並んでいると、ファイルの上でもフォルダー foo の情報を表示しうる。

### 4.2 走査エンジン (Scan Engine)

* **現在の実装**: `GetFileInformationByHandleEx` によるバッファー一括列挙 (64KB)、単一スレッドの深さ優先走査。
  * ディレクトリを `FILE_LIST_DIRECTORY` で開き、`FileIdExtdDirectoryInfo` (FileID 128bit 付き) で列挙する。対応しない FS (FAT 等) では `FileFullDirectoryInfo` に切り替える。どちらも `AllocationSize` (ディスク上のサイズ) を含む。
  * バッファーサイズ 64KB はネットワークドライブ (SMB) で 1 回に返せる上限に合わせている。
  * 子フォルダー名は、走査対象の直下を列挙している間だけ最大 3 個を記録する (以降の走査には影響しない)。
* **Phase 2**:
  * `NtQueryDirectoryFileEx` (`FileIdExtdDirectoryInformation`) を `ntdll.dll` から `GetProcAddress` で動的に取得して使う。取得できない環境では `GetFileInformationByHandleEx` にフォールバックする。
  * サブディレクトリは親ディレクトリのハンドル + 相対名 (`OBJECT_ATTRIBUTES.RootDirectory`) で開き、フルパス文字列の組み立てを避ける。
  * `moodycamel::ConcurrentQueue` + スレッドプール (論理 CPU 数) で並列走査する。HDD (シークペナルティあり) ではスレッド数を 1〜2 に抑える。
  * 一時データは **スレッドごとの** `std::pmr::monotonic_buffer_resource` に確保し、走査終了・中断時に一括解放する (`monotonic_buffer_resource` はスレッドセーフではないため共有しない)。
* **パス**: すべて `\\?\` 形式 (UNC は `\\?\UNC\`) で扱い、MAX_PATH を超えるパスも走査する。
* **キャンセル**: `std::jthread` + `std::stop_token`。ディレクトリごと、および列挙バッファーごとに停止要求を確認する。
  * ただし `GetFileInformationByHandleEx` / `NtQueryDirectoryFileEx` の呼び出し中 (ネットワークドライブで数秒かかることがある) は中断できない。中断応答の KPI はローカルドライブでのみ保証する。
* **経過通知**: 100ms 間隔で集計値を公開し、UI スレッドへ通知する。
* **Phase 3**: 大規模ディレクトリ向けに、一定時間で打ち切って途中結果を「概算」として表示するタイムアウト機能を追加する (時間はユーザー設定可能にする予定)。

### 4.3 キャッシュエンジン (Cache Engine)

* **キー**: `(VolumeSerialNumber, 128bit FileID)` (`GetFileInformationByHandleEx(FileIdInfo)`)。パス文字列の正規化 (大文字小文字・8.3 短縮名・UNC 等) が不要で、USN ジャーナルの FileID とも直接突き合わせられる。
  * FileID を取得できないファイルシステムではキャッシュしない (毎回走査する)。
* **構造**: TTL 付き LRU (`std::list` + `std::unordered_map`)。UI スレッドからのみ使う。
  * 容量: 512 エントリ
  * TTL: 60 秒 (USN による無効化が無い環境で、古い値を表示し続けないため)
  * 時刻は `GetTickCount64()` (32bit tick は 49.7 日で一周するため使わない)
* **登録条件**: 完了した走査結果のみ登録する。中断した走査は登録しない。アクセス拒否による「概算」の結果は登録する (再走査しても変わらないため)。

```cpp
struct CacheKey
{
  uint64_t volume_serial;
  std::array<uint8_t, 16> file_id;
};

struct FolderNode
{
  ScanResult stats;      // total_bytes, file_count, folder_count, is_partial
  uint64_t stored_tick;  // GetTickCount64()
};
```

### 4.4 USN ジャーナル同期エンジン (Phase 3)

USN ジャーナルの用途は **キャッシュの無効化 (Invalidation) のみ** とする。USN レコードにはファイルサイズが含まれず、差分 (Δ) を計算するには全ファイルの旧サイズを保持する必要があり、メモリ目標と両立しないため。

* **処理**: 変更レコードの `ParentFileReferenceNumber` から該当フォルダーを特定し、そのフォルダーとキャッシュ上の祖先ノードを無効化する。次にホバーしたときに再走査する。
  * 祖先を辿るため、キャッシュに親 FileID の対応表を持たせる (詳細は Phase 3 で設計)。
* **待機**: `FSCTL_READ_USN_JOURNAL` の `BytesToWaitFor` で変更が来るまでブロックし、ポーリングしない (アイドル時 CPU 0%)。
* **権限**: 通常権限で読めるか (`FSCTL_READ_UNPRIVILEGED_USN_JOURNAL` 等) を Phase 3 で検証する。
* **フォールバック**: 次の場合は USN を使わず、TTL のみで鮮度を保つ。
  * 権限不足でボリュームを開けない
  * USN ジャーナルが無いファイルシステム (FAT32 / exFAT / ネットワークドライブ)
  * ジャーナルの無効化・再作成・一周 (`FirstUsn` が既読位置を超えた) を検出した場合は、そのボリュームのキャッシュを全破棄する

### 4.5 オーバーレイ描画 (Overlay Renderer)

* **共通**:
  * `WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE` の枠なしウィンドウ。マウス操作はすべて下のウィンドウへ透過する。
  * **イベント駆動 (オンデマンド描画)**: 内容が変わったとき (表示開始・走査の経過・完了) だけ描画する。常時のフレームループは持たない。
  * フォントはシステムの UI フォント (`SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS)`) を使い、DPI が変わったときだけ作り直す。
  * 表示のたびに `SetWindowPos(HWND_TOPMOST)` で最前面へ出し直す (Explorer のツールチップなど、他の最前面ウィンドウより手前に出すため)。
* **Phase 1**: GDI + `UpdateLayeredWindow` (32bit DIB、角丸、1px 枠)。
* **Phase 2**: DirectComposition + Direct2D / DirectWrite に移行し、アンチエイリアスの角丸とドロップシャドウ (`CLSID_D2D1Shadow`) を付ける。非表示が続いたら描画リソースを解放する。

### 4.6 標準ツールチップの抑制 (Tooltip Suppression)

HoverSize の表示中、同じ項目にエクスプローラー標準の情報ヒントが重なって出る二重表示を防ぐ。

* **対象**: HoverSize が表示している項目のエクスプローラーと同じプロセスの `tooltips_class32` ウィンドウ。
* **方式**:
  * 表示開始時に `EnumWindows` で表示中のものを探して隠す (HoverSize より先に出ていた場合)。
  * 表示中だけ `SetWinEventHook(EVENT_OBJECT_SHOW)` を対象プロセスに限定して張り、新たに表示されたものを隠す。非表示になったらフックを外す (非表示中はイベントを一切受け取らない)。
  * 隠し方は `TTM_POP` を `PostMessageW` で送る。Explorer が応答しなくても UI スレッドが止まらないよう、同期送信 (`SendMessage`) は使わない。
* **実測で分かった注意点**: `ShowWindow(SW_HIDE)` でウィンドウを直接隠すと、ツールチップ自身の表示状態と食い違い、その後ファイルなどにカーソルを移しても標準ツールチップが出なくなった。`TTM_POP` のみを使う。
* **制限**: 隠すのは表示された後なので、標準ツールチップが一瞬 (1 フレーム程度) 見える場合がある。Explorer にコードを注入しない限り、表示前に止めることはできない。

---

## 5. 非機能要件 & ベンチマーク KPI

| 測定項目 | 目標値 | 限界許容値 | 測定条件 |
| :--- | :--- | :--- | :--- |
| **パス取得時間** | **< 10 ms** | 30 ms | デバウンス後、解決スレッドが要求を受けてから結果を返すまで |
| **キャッシュヒット時描画** | **< 2 ms** | 5 ms | `UpdateLayeredWindow` 完了まで (DWM の画面反映は含まない) |
| **初回 10 万ファイル走査** | **< 50 ms** | 150 ms | Phase 2 以降。NVMe SSD・ファイルシステムキャッシュがウォームな状態 |
| **スキャン中断応答速度** | **< 1 ms** | 3 ms | ローカルドライブのみ (§4.2) |
| **常駐時 CPU 使用率 (Idle)** | **0.00 %** | 0.05 % | マウス静止中・走査なし |
| **常駐時 RAM 使用量** | **< 20 MB** | 25 MB | プライベートバイト (共有 DLL を含むワーキングセットではない) |

* コールドキャッシュ (再起動直後) や HDD ではディスク I/O が律速となるため、走査時間の KPI の対象外とする。
* 実測 (Debug ビルド、2 回ホバー後): プライベートバイト 4.5 MB / ワーキングセット 32 MB (UIA・Shell の共有 DLL を含む)。

---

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
├── docs/
│   └── SPECIFICATION.md
├── include/
│   ├── app.hpp                   # 常駐アプリ本体 (フック・トレイ・状態管理)
│   ├── core/
│   │   ├── cache_manager.hpp     # CacheKey / TTL + LRU キャッシュ
│   │   ├── path_fetcher.hpp      # UIA + Shell COM によるパス取得
│   │   ├── path_util.hpp         # \\?\ 変換・パス結合・比較
│   │   ├── scanner.hpp           # 非同期走査ジョブ
│   │   └── usn_monitor.hpp       # (Phase 3)
│   └── ui/
│       ├── overlay_window.hpp    # レイヤードウィンドウのツールチップ
│       └── tooltip_suppressor.hpp # エクスプローラー標準ツールチップの抑制
├── res/
│   └── HoverSize.manifest        # asInvoker / Per-Monitor V2 / longPathAware
├── src/
│   ├── main.cpp                  # エントリーポイント・多重起動防止
│   ├── app.cpp
│   ├── core/
│   │   ├── cache_manager.cpp
│   │   ├── path_fetcher.cpp
│   │   ├── scanner.cpp
│   │   └── usn_monitor.cpp       # (Phase 3)
│   └── ui/
│       ├── overlay_window.cpp
│       └── tooltip_suppressor.cpp
├── third_party/                  # (Phase 2) xxHash, moodycamel::ConcurrentQueue 等。clangd の診断対象外
├── bench/                        # (Phase 2) KPI 計測
└── tests/                        # (Phase 2) 単体テスト
```

---

## 7. 段階的実装ロードマップ

### Phase 1: MVP ✅
* [x] CMake プロジェクトと C++23 (MSVC) ビルド環境の構築
* [x] UIA + Shell COM によるホバー中フォルダーのパス取得 (Windows 11 タブ対応)
* [x] `std::jthread` + `FindFirstFileExW` による非同期走査と途中経過の表示
* [x] `(VolumeSerial, FileID)` キーの TTL 付き LRU キャッシュ
* [x] GDI + `UpdateLayeredWindow` による簡易ツールチップ (ライト / ダーク、Per-Monitor DPI)
* [x] タスクトレイアイコンと終了メニュー、多重起動防止

### Phase 2: UI 改善 & Performance
* [x] エクスプローラー標準ツールチップの抑制と、HoverSize の最前面表示
* [x] 直下の子フォルダー名 (最大 3 個) の表示
* [x] ディスク上のサイズ (`AllocationSize`) の取得と「サイズ: X (ディスク上 Y)」表記
* [x] 走査を `GetFileInformationByHandleEx` のバッファー一括列挙に変更
* [ ] `NtQueryDirectoryFileEx` Native API 走査 (動的ロード + `GetFileInformationByHandleEx` フォールバック)
* [ ] スレッドプール + `moodycamel::ConcurrentQueue` による並列走査 (HDD 判定でスレッド数を調整)
* [ ] スレッドごとの `std::pmr` アリーナと、親ハンドル相対オープンによる文字列アロケーション削減
* [ ] DirectComposition / Direct2D 描画への移行 (オンデマンド描画、非表示時のリソース解放)
* [ ] `bench/` による KPI 計測と `tests/` の整備

### Phase 3: Real-Time Sync
* [ ] USN ジャーナル監視によるキャッシュ無効化 (権限・FS 判定とフォールバック)
* [ ] 大規模ディレクトリの走査タイムアウトと「概算」表示

### Phase 4: 使い勝手
* [ ] 設定 (有効 / 無効、デバウンス時間、タイムアウト、ネットワークドライブの走査可否)
* [ ] スタートアップへの登録
* [ ] ナビゲーションペイン・デスクトップ・ファイルダイアログへの対応
* [ ] アプリアイコンとバージョン情報リソース
