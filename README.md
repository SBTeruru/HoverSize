# HoverSize

エクスプローラー (ファイル一覧・ナビゲーションペイン)・デスクトップ・ファイルを開く / 保存ダイアログで、フォルダーにカーソルを合わせると、配下の合計サイズ (ディスク上のサイズ)・子フォルダー名・ファイル数・フォルダー数をツールチップで表示する Windows 常駐ユーティリティです。ファイルにカーソルを合わせた場合は、サイズ・更新日時・種類を表示します。

詳細な仕様は [docs/SPECIFICATION.md](docs/SPECIFICATION.md) を参照してください。

## 動作環境

* Windows 10 1709 以降 / Windows 11 (x64)
* 管理者権限は不要です

## ビルド

Visual Studio 2022 / 2026 (C++ によるデスクトップ開発) と CMake 3.25+、Ninja が必要です。
「x64 Native Tools Command Prompt」から次を実行します。初回は外部ライブラリを GitHub から取得します。

```bat
cmake -G Ninja -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release
```

`build-release\HoverSize.exe` を起動すると、タスクトレイに常駐します。

## 使い方

トレイアイコンの右クリックメニューから次の操作ができます。

* **HoverSize について**: バージョンと設定ファイルの場所を表示します
* **設定ファイルを開く**: `config.json` を開きます。保存するとすぐに反映されます (`renderer` だけは次の起動から)
* **Windows 起動時に実行**: 自動実行の登録 / 解除 (HKCU の Run キー。管理者権限は不要)
* **一時停止 / 再開**
* **終了**

### 設定ファイル (`config.json`)

実行ファイルと同じフォルダーに `config.json` を置くとそれを使います (ポータブル運用)。無ければ `%APPDATA%\HoverSize\config.json` を使い、初回起動時に既定値で作ります。

```json
{
  "debounce_ms": 200,
  "scan_timeout_ms": 500,
  "enable_network_drives": true,
  "cache_ttl_watched_sec": 600,
  "cache_ttl_unwatched_sec": 60,
  "renderer": "dcomp"
}
```

| キー | 内容 |
| :--- | :--- |
| `debounce_ms` | カーソルがこの時間止まったら表示する (0〜5000) |
| `scan_timeout_ms` | フォルダーの走査をこの時間で打ち切り、概算 (`+` 付き) を表示する。0 なら無制限 (0〜600000) |
| `enable_network_drives` | `false` ならネットワークドライブ上のフォルダーを走査しない |
| `cache_ttl_watched_sec` | 変更を追跡しているドライブ (NTFS など) の結果を覚えておく秒数 |
| `cache_ttl_unwatched_sec` | 変更を追跡できないドライブ (FAT・ネットワークなど) の結果を覚えておく秒数 |
| `renderer` | `"dcomp"` (DirectComposition、使えなければ GDI) / `"gdi"` |

範囲外の値や型の違う値は既定値になります。`//` コメントも書けます。

### 起動引数

| 引数 | 内容 |
| :--- | :--- |
| `--renderer=dcomp` | DirectComposition + Direct2D で描画する (`config.json` より優先) |
| `--renderer=gdi` | GDI で描画する (`config.json` より優先) |

## テストとベンチマーク

CMake のオプションで有効にします (既定はどちらも OFF)。

```bat
cmake -G Ninja -B build-release -DCMAKE_BUILD_TYPE=Release -DHOVERSIZE_BUILD_TESTS=ON -DHOVERSIZE_BUILD_BENCHMARKS=ON
cmake --build build-release

rem 単体テスト (Catch2)
build-release\tests\hoversize_tests.exe

rem ベンチマーク (Google Benchmark)。初回は %TEMP%\HoverSizeBench に 10 万ファイルのテスト用ツリーを作ります
build-release\bench\hoversize_bench.exe

rem 任意のフォルダーの走査も計測する
set HOVERSIZE_BENCH_DIR=C:\Program Files
build-release\bench\hoversize_bench.exe --benchmark_filter=EnvDir
```

`ctest --test-dir build-release` でもテストを実行できます。

自前のコードの警告をエラーにするには `-DHOVERSIZE_WARNINGS_AS_ERRORS=ON` を付けます (CI ではこの設定でビルドします)。

### メモリリークの検出 (Debug)

Debug ビルドの単体テストは、MSVC CRT のデバッグヒープでメモリリークを検出します。テストの実行中に確保して解放されなかったブロックが 1 つでもあれば、テストが成功していても終了コードが 1 になり、確保の通し番号・サイズを標準エラーに出します (通し番号は `_CrtSetBreakAlloc` に渡すとデバッガーで確保元を調べられます)。Release ビルドと ASan ビルドでは検出しません。

### AddressSanitizer (ASan)

`-DHOVERSIZE_ENABLE_ASAN=ON` で `/fsanitize=address` を付けてビルドします (外部ライブラリを含む全ターゲット)。範囲外アクセス・解放後の使用などを検出すると、その場でスタックトレースを出して終了コード 1 で終わります。

```bat
cmake -G Ninja -B build-asan -DCMAKE_BUILD_TYPE=Debug -DHOVERSIZE_BUILD_TESTS=ON -DHOVERSIZE_ENABLE_ASAN=ON
cmake --build build-asan
ctest --test-dir build-asan --output-on-failure
```

* 実行には ASan のランタイム (`clang_rt.asan_dynamic-x86_64.dll`) が必要です。「x64 Native Tools Command Prompt」から実行すれば PATH が通っています。
* MSVC の ASan はリーク検出に対応しておらず、確保がデバッグヒープを通らなくなるので、上のリーク検出も働きません。リークは ASan を付けない Debug ビルドで確認してください。

### プロファイリング (Intel VTune Profiler)

Release ビルドでも最適化 (`/O2`) を保ったまま PDB (`/Zi`、リンク時 `/DEBUG:FULL`) を出すので、VTune の Hotspots 解析で関数・ソース行単位に結果を対応付けられます。

```bat
vtune -collect hotspots -result-dir vtune-result -- build-release\bench\hoversize_bench.exe --benchmark_filter=BM_CacheFindHit
vtune -report hotspots -r vtune-result -group-by function,source-file
vtune -report hotspots -r vtune-result -source-object "function=hoversize::core::CacheManager::Find"
```

`/DEBUG` で既定から外れる `/OPT:REF` と `/OPT:ICF` は明示しているので、exe の最適化は PDB を出さない場合と同じです。また `/PDBALTPATH:%_PDB%` で、exe に記録する PDB のパスをファイル名 (`HoverSize.pdb`) だけにしています (配布する exe にビルド環境の絶対パスを残さないため)。VTune やデバッガーには、PDB を exe と同じフォルダーに置くか、シンボルパスで場所を指定してください。

## CI

[.github/workflows/ci.yml](.github/workflows/ci.yml) で、`main` への push とプルリクエストのたびに Windows (MSVC) で次の 3 構成をビルドし、単体テストを実行します (自前のコードの警告はエラー)。

| 構成 | 検出するもの |
| :--- | :--- |
| Debug (leak check) | メモリリーク (CRT デバッグヒープ) |
| Debug + ASan | 範囲外アクセス・解放後の使用など (AddressSanitizer) |
| Release | 最適化した構成での動作。`HoverSize.exe` と `HoverSize.pdb` を成果物 (Artifacts) としてダウンロードできます |
