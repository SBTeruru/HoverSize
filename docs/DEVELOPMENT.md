# 開発ガイド

HoverSize のビルド・テスト・計測の方法をまとめます。動作の詳細と設計は [SPECIFICATION.md](SPECIFICATION.md) を参照してください。

## ビルド

Visual Studio 2022 / 2026 (C++ によるデスクトップ開発) と CMake 3.25+、Ninja が必要です。
「x64 Native Tools Command Prompt」から次を実行します。初回は外部ライブラリを GitHub から取得します。

```bat
cmake -G Ninja -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release
```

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

## プロファイリング (Intel VTune Profiler)

Release ビルドでも最適化 (`/O2`) を保ったまま PDB (`/Zi`、リンク時 `/DEBUG:FULL`) を出すので、VTune の Hotspots 解析で関数・ソース行単位に結果を対応付けられます。

```bat
vtune -collect hotspots -result-dir vtune-result -- build-release\bench\hoversize_bench.exe --benchmark_filter=BM_CacheFindHit
vtune -report hotspots -r vtune-result -group-by function,source-file
vtune -report hotspots -r vtune-result -source-object "function=hoversize::core::CacheManager::Find"
```

`/DEBUG` で既定から外れる `/OPT:REF` と `/OPT:ICF` は明示しているので、exe の最適化は PDB を出さない場合と同じです。また `/PDBALTPATH:%_PDB%` で、exe に記録する PDB のパスをファイル名 (`HoverSize.pdb`) だけにしています (配布する exe にビルド環境の絶対パスを残さないため)。VTune やデバッガーには、PDB を exe と同じフォルダーに置くか、シンボルパスで場所を指定してください。

## 計測 (--trace)

起動引数 `--trace` を付けると、ホバーするたびに次の行を `%TEMP%\HoverSize-trace.log` に追記します。付けなければ何も書かず、時間も取りません。

```
18:17:14.595 resolve #17 surface=file_list by=name total=7.84ms calls=3 | uia=2.78ms/2 folder=0.22ms/1 name=4.28ms/0 hit=0.12ms/0 target=0.43ms/0 -> C:\code\cpp\c.cpp
18:17:14.597 show #17 file after=10.35ms
18:45:08.617 scan #51 finished 2.7ms files=52116 folders=6593 complete=true partial=false reused_children=21
18:33:42.388 children #7 stored=4
```

| 行 | 内容 |
| :--- | :--- |
| `resolve` | パス取得。場所 (`surface`)、ファイル一覧で項目をどう特定したか (`by=name`: 名前 / `view`: ビューの番号 / `fallback`: 表示名・「種類」列で絞り込み)、段階ごとの `時間/Explorer への呼び出し回数` |
| `show` | 要求から表示までの時間と、表示の仕方 (`cache` / `scan` / `file` / `same`) |
| `scan` | 走査の時間と結果 (`finished` / `cancelled`)、キャッシュから再利用した直下の子の数 |
| `children` | 走査中にキャッシュした直下の子フォルダーの数 |

Explorer への呼び出しは、プロセス間呼び出しを行う箇所を `trace::Counted` で包んで数えています。新しく Explorer を呼び出す処理を足したときも、同じように包んでください。

## CI

[.github/workflows/ci.yml](../.github/workflows/ci.yml) で、`main` への push とプルリクエストのたびに Windows (MSVC) で次の 3 構成をビルドし、単体テストを実行します (自前のコードの警告はエラー)。

| 構成 | 検出するもの |
| :--- | :--- |
| Debug (leak check) | メモリリーク (CRT デバッグヒープ) |
| Debug + ASan | 範囲外アクセス・解放後の使用など (AddressSanitizer) |
| Release | 最適化した構成での動作。`HoverSize.exe` と `HoverSize.pdb` を成果物 (Artifacts) としてダウンロードできます |

## リリース

[.github/workflows/release.yml](../.github/workflows/release.yml) で、バージョンのタグを push すると Release 構成でビルド・テストし、[GitHub Releases](https://github.com/SBTeruru/HoverSize/releases) に次のファイルを載せます。

| ファイル | 中身 |
| :--- | :--- |
| `HoverSize-<バージョン>-x64.zip` | `HoverSize.exe`・`README.md`・`LICENSE` |
| `HoverSize-<バージョン>-x64-pdb.zip` | `HoverSize.pdb` (クラッシュの解析・プロファイラー用) |
| `SHA256SUMS.txt` | 上の 2 つの SHA-256 |

手順:

1. `CMakeLists.txt` の `project(HoverSize VERSION x.y.z ...)` を上げてコミットする (仕様書の対象バージョンも合わせる)。
2. `main` に push し、CI が通ることを確かめる。
3. タグを付けて push する: `git tag v1.2.0` → `git push origin v1.2.0`。

* タグと `project(VERSION)` が一致しないとワークフローは失敗する (exe のバージョン情報と配布ファイル名を食い違わせないため)。
* リリースの本文はコミットとプルリクエストから自動で作る (`gh release create --generate-notes`)。リリースの画面から後で書き直せる。
* ワークフローが終わる前に画面から同じタグのリリースを作っていた場合は、作り直さずにファイルだけ添付する (手で書いたタイトル・本文は残る)。
* 失敗した実行を「Re-run」すると、タグが指すコミットのワークフローで動く (後から直したワークフローは使われない)。
* 配布する exe について:
  * **x64 版だけ**: ARM 版の Windows 11 でもエミュレーションで動く。ARM64 版は、手元に実機が無く動作を確かめられないので作らない。
  * **命令セットは既定 (SSE2) のまま**: `/arch:AVX2` などを付けると、対応しない CPU (2013 年より前の CPU や、一部の Pentium / Celeron / Atom) で起動直後に落ちる。走査の時間はほとんどがカーネル内の列挙で、SIMD で速くなる処理も無い。
  * **ランタイムは静的リンク** (`/MT`): Visual C++ 再頒布可能パッケージの無い PC でも動く。
  * **コード署名はしていない**: 初回起動時に SmartScreen の警告が出ることがある (README に回避方法を記載)。
