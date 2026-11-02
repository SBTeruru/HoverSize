# HoverSize v1.2.0 開発計画: 同名項目の取り違えの修正と占有率の表示

## 目的

1. **同名項目の取り違えの修正**: `MultiMC.lnk` (ショートカット) と `MultiMC` (フォルダー) が同じ場所にあると、ショートカットにホバーしてもフォルダーのサイズが出る。表示名からパスを推測せず、カーソル下の項目を Shell から直接特定して直す。
2. **占有率 (%) の表示**: フォルダーのサイズが、親フォルダーやドライブの使用量に占める割合を出す。追加の走査はせず、解決スレッドでのドライブ容量の取得とキャッシュの参照だけで求める。

## 1. 同名項目の取り違えの修正

### 原因

* `.lnk` の拡張子は、「ファイル名拡張子」を表示する設定でも常に隠れる (`NeverShowExt`)。そのため UIA の項目名は、ショートカットもフォルダーも「MultiMC」になる。
* ファイル一覧とデスクトップは、項目名からパスを探す (`ResolveInFolders`)。最初に「フォルダー + 項目名」を試すので、`...\minecraft\MultiMC` (フォルダー) が先に見つかる。
* ナビゲーションペインは `INameSpaceTreeControl::HitTest` で `IShellItem` を直接取るので、起きない。

### 実機での調査 (2026-11-03、`C:\Users\sbter\minecraft`、詳細表示)

| UIA / Shell から読めた値 | MultiMC (フォルダー) | MultiMC (ショートカット) |
| :--- | :--- | :--- |
| `UIA_ItemTypePropertyId` | 空 | 空 |
| 子要素「種類」列 (`AutomationId` = `System.ItemTypeText`) の値 | ファイル フォルダー | ショートカット |
| 項目の `AutomationId` | `1` | `6` |
| `IFolderView2::GetItem(AutomationId)` の `SIGDN_FILESYSPATH` | `...\minecraft\MultiMC` | `...\minecraft\MultiMC.lnk` |

* `ItemType` は空なので、`ItemType` と `SHGetFileInfo(SHGFI_TYPENAME)` を照合する案は使えない。
* 「種類」列は詳細表示で、かつ列を表示しているときにしか無い。
* `AutomationId` は、ビュー内の項目の番号 (`IFolderView` の index) になっていた。フォルダーの 12 項目すべてで一致した。

### 方針: ファイル一覧は番号で項目を引く

1. **ファイル一覧**: UIA の `AutomationId` を番号として `IFolderView2::GetItem` を呼び、`SIGDN_FILESYSPATH` でパスを得る。表示名からは推測しない。
   * `IShellBrowser` は今の現在フォルダーの取得 (`CurrentFolderPath`) と同じものを使う。追加は Explorer への呼び出し 1 回 (`QueryActiveShellView` は今の処理と共有する)。
   * **番号のずれの確認**: 取れた項目の表示名 (`SIGDN_PARENTRELATIVE`) が UIA の項目名と一致しないときは、採用しない (2 へ)。
   * これで、同名のショートカットとフォルダー、拡張子を隠した `twin.md` / `twin.txt`、`desktop.ini` による多言語名を、どれも正確に解決できる。
2. **デスクトップ・ファイルダイアログ、および 1 が使えないとき**: 今の名前による解決 (`ResolveInFolders`) を使う。ただし、候補をすべて集めてから決める。
   * 候補は「フォルダー + 項目名」と「項目名.*」(`FindFileByStem` を、複数の候補を返す形に変える)。
   * 候補が 1 つなら採用する。
   * 候補が 2 つ以上あり、UIA の子要素に「種類」列 (`System.ItemTypeText`) があるときは、各候補の種類名 (`SHGetFileInfo(SHGFI_TYPENAME)`) がその値と一致するものに絞る。
3. **何も表示しない条件** (違う項目のサイズを出すよりはよい):
   * 候補が 2 つ以上あり、「種類」列が無い。
   * 「種類」列の値と一致する候補が 0 個、または 2 つ以上ある。

デスクトップも `IShellWindows::FindWindowSW(SWC_DESKTOP)` から `IFolderView` を取れるので、1 と同じ方式にできる可能性がある (Phase 1 で確認する)。ファイルダイアログはアプリのプロセスにあり、外から `IShellBrowser` を取れないので 2 のまま。

## 2. リパースポイント (シンボリックリンク / ジャンクション)

今は、走査の起点を `FILE_FLAG_OPEN_REPARSE_POINT` なしで開くので、ディレクトリへのリンクにホバーするとリンク先を走査する (例: 隠しジャンクション `C:\Documents and Settings` → `C:\Users`)。走査はこのまま続け、リンクであることを表示で示す。

* **判定**: `FileAttributeTagInfo` のリパースタグが `IO_REPARSE_TAG_MOUNT_POINT` または `IO_REPARSE_TAG_SYMLINK` のものだけをリンク (`is_reparse_link = true`) とする。それ以外のタグ (OneDrive などの `IO_REPARSE_TAG_CLOUD_*`、重複除去など) は通常のフォルダーとして扱う。
* **表示**: タイトルに `(リンク先)` を付けて、リンク先を走査する。
* **ボリュームのマウントポイント**: `GetVolumePathNameW` でボリュームのルートになるフォルダーは「ドライブのルート」として表示し (3 章)、`(リンク先)` は付けない。
* **別のボリュームへのリンク**: 親とボリュームのシリアル番号が違うので、% は出さない。
* **ファイルへのシンボリックリンク**: 今回は対象外。今どおり、ファイルとしてリンク自体のサイズ (0 バイト) を表示する。

## 3. 占有率 (%) の表示

### 用語

* **ドライブのルート**: `C:\` や、フォルダーにマウントしたボリュームのルート (`GetVolumePathNameW` の結果と一致するパス)。
* **ルート直下のフォルダー**: `C:\Program Files` のように、親がドライブのルートであるフォルダー。
* **サブフォルダー**: それ以外のフォルダー。

### 分子・分母

| 対象 | 分子 | 分母 | 表示例 |
| :--- | :--- | :--- | :--- |
| ドライブのルート | ドライブの使用量 (総容量 − 空き容量) | ドライブの総容量 | `使用量: 678 GB / 951 GB (71.3%)` |
| ルート直下のフォルダー | ディスク上のサイズ (`allocated_bytes`) | ドライブの使用量 (ルートを走査した結果があっても、こちらに固定する) | `サイズ: 12.4 GB (ディスク上 12.5 GB)`<br>`ドライブ使用量の 1.8%` |
| サブフォルダー | ディスク上のサイズ (`allocated_bytes`) | 親フォルダーのディスク上のサイズ (キャッシュにある完了済みの結果の `allocated_bytes`) | `サイズ: 2.10 GB (ディスク上 2.11 GB)`<br>`親フォルダーの 16.9%` |

* ドライブの使用量は割り当て単位で数えた値なので、分子は `total_bytes` ではなく `allocated_bytes` にそろえる。
* 空き容量は `GetDiskFreeSpaceExW` の `lpTotalNumberOfFreeBytes` を使う (`lpFreeBytesAvailableToCaller` はクォータの影響を受ける)。
* 親フォルダーの走査は**しない**。親の結果がキャッシュに無ければ % を出さない。

### ドライブのルートの表示

使用量は解決スレッドで取得して、すぐに表示する。ファイル数・フォルダー数・子フォルダー名のための走査も、今どおり続ける。

```
ローカル ディスク (C:)
使用量: 678 GB / 951 GB (71.3%)
サイズ: 120 GB… (ディスク上 121 GB…)
ファイル 1,234…  /  フォルダー 56…
走査中… 3.2 秒
```

### 記号と例外

* **走査中・概算**: 子フォルダーの数字と同じ記号を付ける (`親フォルダーの 16.9%…` / `親フォルダーの 16.9%+`)。
* **小さい値**: 0.1% 未満は `< 0.1%` と表示する。
* **% を出さない**:
  * 親の結果が完了していない (概算)。通常権限では `C:\Program Files` は読めない項目があって概算になるので、その配下のフォルダーでは % が出ない。
  * 分子 > 分母 (親のキャッシュが子より古い、使用量を取ったあとにファイルが減った、など)。
  * 分母が 0。
  * 親とボリュームのシリアル番号が違う (2 章)。

## 4. データ構造とスレッド

### データ構造

`ScanResult` (走査のスナップショット) は変えない。ドライブの容量は別の構造体で持つ。

```cpp
struct VolumeUsage
{
  uint64_t total_bytes = 0;
  uint64_t free_bytes = 0; // lpTotalNumberOfFreeBytes
  uint64_t used_bytes = 0; // total_bytes - free_bytes
};
```

| 構造体 | 追加する項目 |
| :--- | :--- |
| `HoverTarget` (`include/core/path_fetcher.hpp`) | `std::optional<VolumeUsage> volume_usage`、`std::optional<CacheKey> parent_key`、`bool is_volume_root`、`bool parent_is_volume_root`、`bool is_reparse_link` |
| `OverlayContent` (`include/ui/overlay_style.hpp`) | `std::optional<VolumeUsage> volume_usage`、% の分母 (`std::optional<uint64_t>`) と分母の種類 (親フォルダー / ドライブ使用量)、`bool is_reparse_link` |

% は数値のまま `OverlayContent` に渡し、文字列への整形は `overlay_style.cpp` で行う (テストできるようにする)。

### スレッド

* **解決スレッド**: リパースタグの判定、`GetVolumePathNameW`、`GetDiskFreeSpaceExW`、親の `CacheKey` の取得 (`QueryCacheKey(親のパス)`) を行い、`HoverTarget` に入れる。どれもファイルシステムへの問い合わせなので、UI スレッドでは行わない。
* **`enable_network_drives`**: 今は解決後に UI スレッドで判定している (`app.cpp`)。解決スレッドでも使えるように、`PathFetcher::Request` で設定値を渡す。`false` でネットワーク上のパスなら、ドライブ容量と親のキーを取得しない。`disk_space.cpp` は設定を知らない (呼ぶかどうかは解決側で決める)。
* **UI スレッド (`App::BuildContent`)**: 親の結果を `CacheManager::Peek(parent_key)` で引き、完了済みなら `allocated_bytes` を分母として `OverlayContent` に入れる。表示を更新するたびに引き直す (ホバー中に親の結果が入ることはないが、無効化で消えることはある)。
* **`CacheManager::Peek`**: `const ScanResult* Peek(const CacheKey&) const`。LRU の順序を変えない。無い・期限切れなら `nullptr` を返し、期限切れのエントリは消さない (`const` のため。消すのは `Find` と `PurgeExpired`)。ポインターの有効期間は `Find` と同じ。

## 5. 変更するファイル

| 役割 | ファイル |
| :--- | :--- |
| UIA のキャッシュ要求 (`AutomationId`)・番号による項目の取得・リパースタグ・容量と親キーの取得 | `src/core/path_fetcher.cpp`, `include/core/path_fetcher.hpp` |
| 名前による解決 (候補を集めて絞り込む) | `src/core/hover_surface.cpp`, `include/core/hover_surface.hpp` |
| 項目名 + 拡張子の候補 | `src/core/file_info.cpp`, `include/core/file_info.hpp` |
| ドライブの容量・ボリュームのルートの判定 (新規) | `src/core/disk_space.cpp`, `include/core/disk_space.hpp` |
| `Peek` | `src/core/cache_manager.cpp`, `include/core/cache_manager.hpp` |
| % の分母を求めて表示に渡す | `src/app.cpp`, `include/app.hpp` |
| 表示する行の組み立て | `src/ui/overlay_style.cpp`, `include/ui/overlay_style.hpp` |
| テスト | `tests/test_hover_surface.cpp`, `tests/test_file_info.cpp`, `tests/test_disk_space.cpp` (新規), `tests/test_cache_manager.cpp`, `tests/test_overlay_style.cpp`, `tests/file_tree.hpp` (ジャンクションの作成) |
| ドキュメント | `docs/SPECIFICATION.md`, `README.md` |

## 6. 作業

### Phase 1: 同名項目の取り違えの修正

* [x] `C:\Users\sbter\minecraft` の詳細表示で、`ItemType` が空であること、`AutomationId` が `IFolderView` の番号と一致することを確認 (2026-11-03)
* [ ] ほかの表示でも番号が一致するか確認する: 大アイコン・一覧・並べて表示、グループで表示 (種類)、並べ替えの変更、スクロールした先の項目 (仮想化)
* [ ] デスクトップで `FindWindowSW(SWC_DESKTOP)` の `IFolderView` と UIA の項目の番号が一致するか確認する
* [ ] `path_fetcher.cpp`: キャッシュ要求に `UIA_AutomationIdPropertyId` を追加し、ファイル一覧では `IFolderView2::GetItem` で項目を取得する (表示名の一致を確かめ、だめなら名前による解決へ)
* [ ] `file_info.cpp`: `FindFileByStem` を、候補をすべて返す形に変える
* [ ] `hover_surface.cpp`: `ResolveInFolders` で候補を集め、1 つならそれ、複数なら「種類」列の値で絞り込む (何も表示しない条件も含める)
* [ ] テスト: `MultiMC` と `MultiMC.lnk` が並ぶフォルダーでの名前による解決 (種類名あり → それぞれに解決、種類名なし → 解決しない)、`twin.md` / `twin.txt` を種類名で区別できること

### Phase 2: リパースポイントと `(リンク先)`

* [ ] リパースタグからリンクかどうかを判定する関数を切り出す (`MOUNT_POINT` / `SYMLINK` のみ)
* [ ] 解決スレッドで `is_reparse_link` を設定し、`overlay_style.cpp` でタイトルに `(リンク先)` を付ける (ボリュームのルートとして扱うときは付けない)
* [ ] テスト: `tests/file_tree.hpp` に `FSCTL_SET_REPARSE_POINT` でジャンクションを作るヘルパーを追加し (管理者権限は不要)、ジャンクションはリンク・普通のフォルダーはリンクでないと判定されること

### Phase 3: ドライブの容量と `Peek`

* [ ] `disk_space.cpp`: `GetVolumePathNameW` によるボリュームのルートの判定と、`GetDiskFreeSpaceExW` による `VolumeUsage` の取得
* [ ] `PathFetcher::Request` で `enable_network_drives` を渡し、解決スレッドで `volume_usage`・`parent_key`・`is_volume_root`・`parent_is_volume_root` を設定する
* [ ] `CacheManager::Peek` を追加する
* [ ] テスト: `Peek` が LRU の順序を変えないこと、期限切れで `nullptr` を返しエントリは残ること。`disk_space` の正常系 (一時フォルダーのドライブで 使用量 ≤ 総容量)・ボリュームのルートの判定・存在しないパス

### Phase 4: % の表示

* [ ] `App::BuildContent`: 分母 (親の `allocated_bytes` またはドライブの使用量) を求め、`OverlayContent` に入れる
* [ ] `overlay_style.cpp`: `親フォルダーの X.X%` / `ドライブ使用量の X.X%` (小数第 1 位、記号 `…` / `+`、`< 0.1%`)、ドライブのルートの `使用量:` の行
* [ ] テスト: 親あり・親なし・ルート直下・ドライブのルート・`< 0.1%`・分子 > 分母・分母 0・走査中 (`…`)・概算 (`+`)

### Phase 5: 検証とドキュメント

* [ ] Debug (CRT のリーク検出)・Debug + ASan・Release (警告をエラー扱い) の 3 構成でテストがすべて通ること
* [ ] 実機で `MultiMC` / `MultiMC.lnk` がそれぞれ正しく表示されること
* [ ] 実機でメモリが増えていないこと (待機中のプライベートバイト 4.4〜4.7 MB、C: を監視中 約 17.7 MB)
* [ ] `docs/SPECIFICATION.md` (解決の手順・既知の制限・表示の仕様) と `README.md` の更新
