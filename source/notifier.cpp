/*
 * Copyright (c) Atmosphère-NX
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms and conditions of the GNU General Public License,
 * version 2, as published by the Free Software Foundation.
 *
 * This program is distributed in the hope it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 * FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License for
 * more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */
#include <haze.hpp>
#include <haze/host_metadata.hpp>
#include <haze/notifier.hpp>
#include <haze/notify_icon.hpp>
#include <haze/settings.hpp>
#include <sys/stat.h>
#include <dirent.h>
#include <cctype>
#include <unistd.h>

namespace haze::notify {

    namespace {

        constexpr const char *UltrahandDirectory = "sdmc:/config/ultrahand";
        constexpr const char *NotifyDirectory    = "sdmc:/config/ultrahand/notifications/";
        constexpr const char *AssetsDirectory    = "sdmc:/config/ultrahand/assets";
        constexpr const char *IconDirectory      = "sdmc:/config/ultrahand/assets/notifications/";
        constexpr const char *UltrahandConfigPath = "sdmc:/config/ultrahand/config.ini";
        /* Ultrahand takes the icon from the file name up to its last '-' (SysHaze.rgba), and
         * the switch to silence an app from the name up to its first '-' (SysHaze.flag). */
        constexpr const char *AppName            = "SysHaze";
        constexpr const char *Title              = "sys-haze";
        constexpr int FontSize                   = 21;

        constexpr u64 ProgressIntervalNs = 500'000'000;
        /* Speed and time left are shown once data has moved for this long. */
        constexpr u64 SpeedWarmupNs      = 1'500'000'000;

        /* ---- Text ---------------------------------------------------------------------------
         *
         * The notifications' text in Ultrahand's language (default_lang in
         * sdmc:/config/ultrahand/config.ini, read once per notification or batch). Built in, so
         * the module needs no file of its own; English for any other language. Each line is a
         * format for snprintf: %s takes a number, a size, a name or a time, already formatted.
         * Where a language's plural depends on the number, the count comes after a colon
         * instead. No quote or backslash: the text goes into JSON as it is. */
        struct Strings {
            const char *code;
            const char *connected_over;   /* "USB 3.0" */
            const char *connected;
            const char *disconnected;
            const char *receiving;        /* progress: first word */
            const char *sending;
            const char *files_count;      /* count */
            const char *bytes_of;         /* done, total */
            const char *time_left;        /* duration */
            const char *elapsed;          /* duration: so far, when the size is not known */
            const char *received_files;   /* count, size */
            const char *received_file;    /* size */
            const char *received_bytes;   /* size */
            const char *sent_files;
            const char *sent_file;
            const char *sent_bytes;
            const char *transfer_failed;
            const char *transfer_ended;
            const char *in_time;          /* duration */
            const char *failed;           /* count */
            const char *deleted_one;      /* name */
            const char *deleted_many;     /* count */
            const char *renamed_one;      /* old name */
            const char *renamed_to;       /* new name */
            const char *renamed_many;     /* count */
        };

        constexpr Strings Languages[] = {
            { "en", "Connected over %s", "Connected", "Disconnected", "Receiving", "Sending",
              "%s files", "%s / %s", "%s left", "%s elapsed",
              "Received %s files (%s)", "Received 1 file (%s)", "Received %s", "Sent %s files (%s)", "Sent 1 file (%s)", "Sent %s",
              "Transfer failed", "Transfer ended", "in %s", "%s failed",
              "Deleted %s", "Deleted %s items", "Renamed %s", "to %s", "Renamed %s items" },
            { "de", "Verbunden über %s", "Verbunden", "Getrennt", "Empfange", "Sende",
              "%s Dateien", "%s / %s", "noch %s", "%s vergangen",
              "%s Dateien empfangen (%s)", "1 Datei empfangen (%s)", "%s empfangen", "%s Dateien gesendet (%s)", "1 Datei gesendet (%s)", "%s gesendet",
              "Übertragung fehlgeschlagen", "Übertragung beendet", "in %s", "%s fehlgeschlagen",
              "%s gelöscht", "%s Elemente gelöscht", "%s umbenannt", "in %s", "%s Elemente umbenannt" },
            { "es", "Conectado por %s", "Conectado", "Desconectado", "Recibiendo", "Enviando",
              "%s archivos", "%s / %s", "quedan %s", "%s transcurrido",
              "Recibidos %s archivos (%s)", "Recibido 1 archivo (%s)", "Recibido %s", "Enviados %s archivos (%s)", "Enviado 1 archivo (%s)", "Enviado %s",
              "Error en la transferencia", "Transferencia finalizada", "en %s", "Fallidos: %s",
              "Eliminado: %s", "Eliminados %s elementos", "Renombrado: %s", "a %s", "Renombrados %s elementos" },
            { "fr", "Connecté en %s", "Connecté", "Déconnecté", "Réception", "Envoi",
              "%s fichiers", "%s / %s", "encore %s", "%s écoulé",
              "%s fichiers reçus (%s)", "1 fichier reçu (%s)", "%s reçus", "%s fichiers envoyés (%s)", "1 fichier envoyé (%s)", "%s envoyés",
              "Échec du transfert", "Transfert terminé", "en %s", "Échecs : %s",
              "Supprimé : %s", "%s éléments supprimés", "Renommé : %s", "en %s", "%s éléments renommés" },
            { "it", "Connesso via %s", "Connesso", "Disconnesso", "Ricezione", "Invio",
              "%s file", "%s / %s", "mancano %s", "%s trascorso",
              "Ricevuti %s file (%s)", "Ricevuto 1 file (%s)", "Ricevuti %s", "Inviati %s file (%s)", "Inviato 1 file (%s)", "Inviati %s",
              "Trasferimento non riuscito", "Trasferimento terminato", "in %s", "Non riusciti: %s",
              "Eliminato: %s", "Eliminati %s elementi", "Rinominato: %s", "in %s", "Rinominati %s elementi" },
            { "ja", "%sで接続しました", "接続しました", "切断しました", "受信中", "送信中",
              "%s個のファイル", "%s / %s", "残り %s", "経過 %s",
              "%s個のファイルを受信 (%s)", "1個のファイルを受信 (%s)", "%sを受信", "%s個のファイルを送信 (%s)", "1個のファイルを送信 (%s)", "%sを送信",
              "転送に失敗しました", "転送が終了しました", "所要時間 %s", "失敗: %s件",
              "%sを削除しました", "%s個の項目を削除しました", "%sの名前を変更しました", "→ %s", "%s個の項目の名前を変更しました" },
            { "ko", "연결됨 (%s)", "연결됨", "연결 해제됨", "받는 중", "보내는 중",
              "파일 %s개", "%s / %s", "%s 남음", "%s 경과",
              "파일 %s개 받음 (%s)", "파일 1개 받음 (%s)", "%s 받음", "파일 %s개 보냄 (%s)", "파일 1개 보냄 (%s)", "%s 보냄",
              "전송 실패", "전송 종료", "소요 시간 %s", "실패: %s개",
              "삭제됨: %s", "항목 %s개 삭제됨", "이름 변경됨: %s", "→ %s", "항목 %s개 이름 변경됨" },
            { "nl", "Verbonden via %s", "Verbonden", "Verbinding verbroken", "Ontvangen", "Verzenden",
              "%s bestanden", "%s / %s", "nog %s", "%s verstreken",
              "%s bestanden ontvangen (%s)", "1 bestand ontvangen (%s)", "%s ontvangen", "%s bestanden verzonden (%s)", "1 bestand verzonden (%s)", "%s verzonden",
              "Overdracht mislukt", "Overdracht beëindigd", "in %s", "Mislukt: %s",
              "%s verwijderd", "%s items verwijderd", "%s hernoemd", "naar %s", "%s items hernoemd" },
            { "pl", "Połączono przez %s", "Połączono", "Rozłączono", "Odbieranie", "Wysyłanie",
              "plików: %s", "%s / %s", "zostało %s", "upłynęło %s",
              "Odebrano plików: %s (%s)", "Odebrano 1 plik (%s)", "Odebrano %s", "Wysłano plików: %s (%s)", "Wysłano 1 plik (%s)", "Wysłano %s",
              "Przesyłanie nie powiodło się", "Przesyłanie zakończone", "w %s", "Nieudane: %s",
              "Usunięto: %s", "Usunięto elementów: %s", "Zmieniono nazwę: %s", "na %s", "Zmieniono nazwy elementów: %s" },
            { "pt", "Conectado via %s", "Conectado", "Desconectado", "Recebendo", "Enviando",
              "%s arquivos", "%s / %s", "faltam %s", "%s decorrido",
              "%s arquivos recebidos (%s)", "1 arquivo recebido (%s)", "%s recebidos", "%s arquivos enviados (%s)", "1 arquivo enviado (%s)", "%s enviados",
              "Falha na transferência", "Transferência concluída", "em %s", "Com falha: %s",
              "Excluído: %s", "%s itens excluídos", "Renomeado: %s", "para %s", "%s itens renomeados" },
            { "ru", "Подключено через %s", "Подключено", "Отключено", "Получение", "Отправка",
              "файлов: %s", "%s / %s", "осталось %s", "прошло %s",
              "Получено файлов: %s (%s)", "Получен 1 файл (%s)", "Получено %s", "Отправлено файлов: %s (%s)", "Отправлен 1 файл (%s)", "Отправлено %s",
              "Ошибка передачи", "Передача завершена", "за %s", "Ошибок: %s",
              "Удалено: %s", "Удалено элементов: %s", "Переименовано: %s", "в %s", "Переименовано элементов: %s" },
            { "uk", "Підключено через %s", "Підключено", "Відключено", "Отримання", "Надсилання",
              "файлів: %s", "%s / %s", "залишилось %s", "минуло %s",
              "Отримано файлів: %s (%s)", "Отримано 1 файл (%s)", "Отримано %s", "Надіслано файлів: %s (%s)", "Надіслано 1 файл (%s)", "Надіслано %s",
              "Помилка передавання", "Передавання завершено", "за %s", "Помилок: %s",
              "Видалено: %s", "Видалено елементів: %s", "Перейменовано: %s", "на %s", "Перейменовано елементів: %s" },
            { "zh-cn", "已通过 %s 连接", "已连接", "已断开连接", "正在接收", "正在发送",
              "%s 个文件", "%s / %s", "剩余 %s", "已用 %s",
              "已接收 %s 个文件 (%s)", "已接收 1 个文件 (%s)", "已接收 %s", "已发送 %s 个文件 (%s)", "已发送 1 个文件 (%s)", "已发送 %s",
              "传输失败", "传输结束", "用时 %s", "失败: %s 个",
              "已删除 %s", "已删除 %s 个项目", "已重命名 %s", "为 %s", "已重命名 %s 个项目" },
            { "zh-tw", "已透過 %s 連線", "已連線", "已中斷連線", "正在接收", "正在傳送",
              "%s 個檔案", "%s / %s", "剩餘 %s", "已用 %s",
              "已接收 %s 個檔案 (%s)", "已接收 1 個檔案 (%s)", "已接收 %s", "已傳送 %s 個檔案 (%s)", "已傳送 1 個檔案 (%s)", "已傳送 %s",
              "傳輸失敗", "傳輸結束", "耗時 %s", "失敗: %s 個",
              "已刪除 %s", "已刪除 %s 個項目", "已重新命名 %s", "為 %s", "已重新命名 %s 個項目" },
        };

        /* Each format takes exactly its %s (no other %), and no line has a quote or backslash. */
        consteval bool Valid(const char *format, int args) {
            for (const char *p = format; *p != '\0'; ++p) {
                if (*p == '"' || *p == '\\') {
                    return false;
                }
                if (*p == '%') {
                    if (p[1] != 's' || args-- == 0) {
                        return false;
                    }
                    ++p;
                }
            }
            return args == 0;
        }

        consteval bool ValidLanguages() {
            for (const Strings &s : Languages) {
                if (!Valid(s.connected_over, 1) || !Valid(s.connected, 0) || !Valid(s.disconnected, 0) ||
                    !Valid(s.receiving, 0) || !Valid(s.sending, 0) ||
                    !Valid(s.files_count, 1) || !Valid(s.bytes_of, 2) || !Valid(s.time_left, 1) || !Valid(s.elapsed, 1) ||
                    !Valid(s.received_files, 2) || !Valid(s.received_file, 1) || !Valid(s.received_bytes, 1) ||
                    !Valid(s.sent_files, 2) || !Valid(s.sent_file, 1) || !Valid(s.sent_bytes, 1) ||
                    !Valid(s.transfer_failed, 0) || !Valid(s.transfer_ended, 0) || !Valid(s.in_time, 1) || !Valid(s.failed, 1) ||
                    !Valid(s.deleted_one, 1) || !Valid(s.deleted_many, 1) || !Valid(s.renamed_one, 1) ||
                    !Valid(s.renamed_to, 1) || !Valid(s.renamed_many, 1)) {
                    return false;
                }
            }
            return true;
        }
        static_assert(ValidLanguages(), "a notification string has the wrong placeholders");

        /* Ultrahand's language: default_lang in its [ultrahand] section (English if unset or not
         * one of the above). */
        const Strings &Text() {
            char code[8] = "";
            if (FILE *f = fopen(UltrahandConfigPath, "r"); f != nullptr) {
                char line[160];
                bool in_section = false;
                while (fgets(line, sizeof(line), f)) {
                    char *p = line;
                    while (*p == ' ' || *p == '\t') {
                        ++p;
                    }
                    if (*p == '[') {
                        in_section = std::strncmp(p, "[ultrahand]", 11) == 0;
                        continue;
                    }
                    if (!in_section || std::strncmp(p, "default_lang", 12) != 0) {
                        continue;
                    }
                    p += 12;
                    while (*p == ' ' || *p == '\t') {
                        ++p;
                    }
                    if (*p++ != '=') {
                        continue;
                    }
                    while (*p == ' ' || *p == '\t' || *p == '"' || *p == '\'') {
                        ++p;
                    }
                    size_t n = 0;
                    while (n + 1 < sizeof(code) && (std::isalnum(static_cast<unsigned char>(p[n])) || p[n] == '-')) {
                        code[n] = std::tolower(static_cast<unsigned char>(p[n]));
                        ++n;
                    }
                    code[n] = '\0';
                    break;
                }
                fclose(f);
            }
            for (const Strings &strings : Languages) {
                if (std::strcmp(strings.code, code) == 0) {
                    return strings;
                }
            }
            return Languages[0];
        }

        /* ---- State ------------------------------------------------------------------------ */

        struct Totals {
            u32 files;
            u64 bytes;
        };

        struct Batch {
            bool active;
            Direction direction;          /* of the latest activity */
            u64 start_tick;
            u64 last_tick;
            Totals received;
            Totals sent;
            u32 failures;

            /* The file moving now */
            char file_name[256];          /* JSON-escaped; empty: none */
            u64 file_size;                /* UINT64_MAX: unknown */
            u64 file_bytes;               /* moved so far, not yet in received/sent */
            bool file_open;               /* begun (BeginFile) and not ended yet (CountBytes, CountFailure) */

            /* The progress notification */
            const Strings *text;          /* its language, read at the batch's start */
            bool progress_wanted;         /* notifications on: it is (to be) shown */
            char progress_path[96];       /* empty: not written yet */
            u64 progress_tick;            /* last written */
            u64 speed_tick;               /* last speed sample */
            u64 speed_bytes;
            u64 speed;                    /* bytes per second, smoothed; 0: not known yet */
            u64 data_start_tick;          /* first data moved; 0: none yet */
        };

        /* Deletions not shown yet are kept by their path's hash, so one the host follows with a
         * new object of the same path (an overwrite: hosts delete the old file first) is
         * dropped. The first few keep their names, to name the one left. */
        constexpr size_t MaxPendingDeletes = 64;
        constexpr size_t NamedDeletes      = 4;

        struct Changes {
            u64 last_tick;
            u32 deleted;                  /* not overwritten */
            u32 renamed;
            u32 listed;                   /* in delete_hash */
            u32 delete_hash[MaxPendingDeletes];   /* 0: overwritten */
            char deleted_name[NamedDeletes][256]; /* JSON-escaped */
            char renamed_from[256];       /* the one renamed */
            char renamed_to[256];
        };

        u32 PathHash(const char *path) {
            u32 h = 2166136261u;
            for (const unsigned char *p = reinterpret_cast<const unsigned char *>(path); *p != 0; ++p) {
                h = (h ^ *p) * 16777619u;
            }
            return h != 0 ? h : 1;
        }

        constinit UsbDeviceSpeed g_speed = UsbDeviceSpeed_None;
        constinit bool g_announced = false;
        constinit bool g_disconnect_pending = false;
        constinit u64 g_disconnect_tick = 0;
        constinit bool g_icon_checked = false;
        constinit Batch g_batch = {};
        constinit Changes g_changes = {};
        /* The size the host gave for the file it is about to send (SendObjectInfo), for one
         * whose data doesn't say (UINT64_MAX: none) */
        constinit u64 g_expected_size = UINT64_MAX;

        bool Exists(const char *path) {
            struct stat st;
            return stat(path, std::addressof(st)) == 0;
        }

        /* Reads config.ini again first (at most once a second), so the overlay's switch
         * applies while a host stays connected. */
        bool Enabled() {
            settings::Refresh();
            return settings::Get().notifications && Exists(UltrahandDirectory);
        }

        /* ---- Formatting ------------------------------------------------------------------- */

        /* To 3 significant figures: 1.23 GB, 12.3 GB, 201 MB, 0.979 GB (from 1000 of a unit on, the next one), 512 KB, 37 B. */
        void FormatBytes(char *out, size_t size, u64 bytes) {
            static constexpr const char *Units[] = { "KB", "MB", "GB", "TB" };
            if (bytes < 1024) {
                std::snprintf(out, size, "%llu B", static_cast<unsigned long long>(bytes));
                return;
            }
            u64 unit = 1024;
            size_t index = 0;
            while (index + 1 < std::size(Units) && bytes >= unit * 1000) {
                unit *= 1024;
                index++;
            }
            /* The most decimals (3, 2, 1, 0) that keep it to 3 digits once rounded. */
            int decimals = 3;
            u64 scale = 1000, rounded = 0;
            for (; decimals >= 0; decimals--, scale /= 10) {
                rounded = (bytes * scale + unit / 2) / unit;
                if (rounded < 1000 || decimals == 0) {
                    break;
                }
            }
            if (decimals == 0) {
                std::snprintf(out, size, "%llu %s", static_cast<unsigned long long>(rounded), Units[index]);
            } else {
                std::snprintf(out, size, "%llu.%0*llu %s", static_cast<unsigned long long>(rounded / scale), decimals,
                              static_cast<unsigned long long>(rounded % scale), Units[index]);
            }
        }

        /* 244.4 MB/s */
        void FormatSpeed(char *out, size_t size, u64 bytes_per_second) {
            char amount[24];
            FormatBytes(amount, sizeof(amount), bytes_per_second);
            std::snprintf(out, size, "%s/s", amount);
        }

        /* 4.21s, 12.4s, 3m 07s, 1h 02m 07s: decimals only under a minute (two under ten
         * seconds, one from ten on). */
        void FormatDuration(char *out, size_t size, u64 ns) {
            const u64 hundredths = (ns + 5'000'000) / 10'000'000;
            if (hundredths < 1000) {
                std::snprintf(out, size, "%llu.%02llus", static_cast<unsigned long long>(hundredths / 100),
                              static_cast<unsigned long long>(hundredths % 100));
                return;
            }
            const u64 tenths = (ns + 50'000'000) / 100'000'000;
            if (tenths < 600) {
                std::snprintf(out, size, "%llu.%llus", static_cast<unsigned long long>(tenths / 10),
                              static_cast<unsigned long long>(tenths % 10));
                return;
            }
            const u64 seconds = (ns + 500'000'000) / 1'000'000'000;
            const unsigned long long h = seconds / 3600, m = (seconds % 3600) / 60, sec = seconds % 60;
            if (h == 0) {
                std::snprintf(out, size, "%llum %02llus", m, sec);
            } else {
                std::snprintf(out, size, "%lluh %02llum %02llus", h, m, sec);
            }
        }

        /* 0:10, 12:05, 1:02:03 */
        void FormatClock(char *out, size_t size, u64 seconds) {
            const unsigned long long h = seconds / 3600, m = (seconds % 3600) / 60, s = seconds % 60;
            if (h != 0) {
                std::snprintf(out, size, "%llu:%02llu:%02llu", h, m, s);
            } else {
                std::snprintf(out, size, "%llu:%02llu", m, s);
            }
        }

        /* 1,500 */
        void FormatCount(char *out, size_t size, u32 count) {
            if (count < 1000) {
                std::snprintf(out, size, "%u", count);
            } else if (count < 1000000) {
                std::snprintf(out, size, "%u,%03u", count / 1000, count % 1000);
            } else {
                std::snprintf(out, size, "%u,%03u,%03u", count / 1000000, (count / 1000) % 1000, count % 1000);
            }
        }

        /* A path's own name, made safe for JSON (quote and backslash escaped, control
         * characters left out). Whole up to MaxNameBytes (Ultrahand scrolls a line too wide to
         * show: "scroll"), past that shortened at a character's start, with an ellipsis. */
        constexpr size_t MaxNameBytes = 120;

        void FormatName(char *out, size_t size, const char *path) {
            const char *name = path;
            if (const char *slash = std::strrchr(path, '/'); slash != nullptr) {
                name = slash + 1;
            }
            const size_t length = std::strlen(name);
            size_t keep = length;
            if (length > MaxNameBytes) {
                keep = MaxNameBytes;
                while (keep > 0 && (static_cast<unsigned char>(name[keep]) & 0xC0) == 0x80) {
                    --keep;
                }
            }
            size_t used = 0;
            for (size_t i = 0; i < keep && used + 3 < size; ++i) {
                const unsigned char c = static_cast<unsigned char>(name[i]);
                if (c < 0x20) {
                    continue;
                }
                if (c == '"' || c == '\\') {
                    out[used++] = '\\';
                }
                out[used++] = static_cast<char>(c);
            }
            if (keep < length && used + 4 < size) {
                std::memcpy(out + used, "\xE2\x80\xA6", 3);   /* … */
                used += 3;
            }
            out[used] = '\0';
        }

        /* A new line: "\n" (as JSON writes it) when there is text before, then the format
         * with up to two arguments. */
        void AppendLine(char *out, size_t size, const char *format, const char *a = nullptr, const char *b = nullptr) {
            size_t used = std::strlen(out);
            if (used != 0) {
                if (used + 3 > size) {
                    return;
                }
                std::memcpy(out + used, "\\n", 3);
                used += 2;
            }
            std::snprintf(out + used, size - used, format, a, b);
        }

        /* " · " and the text, on the current line. */
        void AppendPart(char *out, size_t size, const char *text) {
            const size_t used = std::strlen(out);
            std::snprintf(out + used, size - used, "%s%s", used != 0 ? " \xC2\xB7 " : "", text);
        }

        /* "Received 12 files (1.4 GB)" on a line of its own. */
        void AppendTotals(char *out, size_t size, const char *files_format, const char *file_format, const char *bytes_format, const Totals &totals) {
            char amount[24];
            FormatBytes(amount, sizeof(amount), totals.bytes);
            if (totals.files > 1) {
                char count[16];
                FormatCount(count, sizeof(count), totals.files);
                AppendLine(out, size, files_format, count, amount);
            } else if (totals.files == 1) {
                AppendLine(out, size, file_format, amount);
            } else {
                AppendLine(out, size, bytes_format, amount);
            }
        }

        /* ---- Files ------------------------------------------------------------------------ */

        /* The icon file holds exactly this build's icon: compared a run at a time (64 KB read
         * once per start), so an icon from an older version is replaced. */
        bool IconIsCurrent(const char *path) {
            FILE *f = fopen(path, "rb");
            if (f == nullptr) {
                return false;
            }
            u8 chunk[1024];
            size_t have = 0, used = 0;
            bool same = true;
            for (size_t i = 0; same && i + 5 <= sizeof(IconRuns); i += 5) {
                for (u32 n = 0; same && n < IconRuns[i]; n++) {
                    if (used == have) {
                        have = fread(chunk, 1, sizeof(chunk), f);
                        used = 0;
                        if (have < 4) {
                            same = false;
                            break;
                        }
                    }
                    same = std::memcmp(chunk + used, IconRuns + i + 1, 4) == 0;
                    used += 4;
                }
            }
            /* Nothing after the icon */
            same = same && used == have && fgetc(f) == EOF;
            fclose(f);
            return same;
        }

        /* What a notification is to Ultrahand: a plain one; live ("update": true: shown again
         * in place when its file changes, and up until its final text); or a live one's final
         * text ("update": false: from now on it times out as any other). */
        enum class Kind { Plain, Live, Final };
        /* Live: "live_timeout": Ultrahand takes it down when its text hasn't changed for this
         * long (it changes every second while data moves), so a transfer cut off where this
         * module can't see it (the host cancelled mid-file, the cable pulled) doesn't leave it
         * up for good. */

        /* The notification's JSON. */
        int MakeJson(char *json, size_t size, const char *text, bool silent, Kind kind) {
            /* The text a little under Ultrahand's default with a title (24). */
            /* "scroll": a long name moves along its line instead of wrapping onto the next. */
            const int length = std::snprintf(json, size, "{\"title\":\"%s\",\"text\":\"%s\",\"font_size\":%d,\"scroll\":true%s%s}", Title, text, FontSize,
                                             silent ? ",\"silent\":\"true\"" : "",
                                             kind == Kind::Live ? ",\"update\":true,\"live_timeout\":15000" : kind == Kind::Final ? ",\"update\":false" : "");
            if (length <= 0 || static_cast<size_t>(length) >= size) {
                return -1;
            }
            return length;
        }

        /* Posts a notification (the caller checks Enabled first); the path it was written to
         * goes to out_path when given. */
        void Post(const char *text, bool silent, Kind kind = Kind::Plain, char *out_path = nullptr, size_t out_size = 0) {
            EnsureIcon();
            mkdir(NotifyDirectory, 0777);

            char json[1280];
            const int length = MakeJson(json, sizeof(json), text, silent, kind);
            if (length < 0) {
                return;
            }

            /* Written under another name, then renamed, so Ultrahand never reads half a file.
             * The number after the dash must be the system tick it was written at: Ultrahand
             * reads it to drop notifications that waited too long, and drops any from the
             * future. Two in the same tick take the next one, so each name is unique. */
            static constinit u64 s_last_tick = 0;
            u64 tick = armGetSystemTick();
            if (tick <= s_last_tick) {
                tick = s_last_tick + 1;
            }
            s_last_tick = tick;
            char tmp_path[96], path[96];
            std::snprintf(tmp_path, sizeof(tmp_path), "%s%s-%llu.tmp", NotifyDirectory, AppName, static_cast<unsigned long long>(tick));
            std::snprintf(path, sizeof(path), "%s%s-%llu.notify", NotifyDirectory, AppName, static_cast<unsigned long long>(tick));

            FILE *f = fopen(tmp_path, "wb");
            if (f == nullptr) {
                return;
            }
            const bool ok = fwrite(json, 1, length, f) == static_cast<size_t>(length);
            fclose(f);
            if (!ok || rename(tmp_path, path) != 0) {
                remove(tmp_path);
                return;
            }

            if (out_path != nullptr) {
                std::snprintf(out_path, out_size, "%s", path);
            }
        }

        /* Writes a shown notification's file again, in place (r+: only if it is still there).
         * Gone: dismissed. Busy: Ultrahand has it open to read it (fs lets only one process
         * open a file while it is written), so it can't be opened now; next time. The size is set first: fs writes no further than a
         * file's end unless it was opened to append, which r+ may not do (libounce), and a
         * longer text would then never be written. Ultrahand reading it halfway gets JSON it
         * can't parse and keeps the text it has. */
        enum class Written { Yes, Busy, Gone };

        /* Whether a file is listed in its folder. Not stat: fs opens the file for that, which
         * fails while Ultrahand has it open, as if it were gone. */
        bool Listed(const char *path) {
            const char *slash = std::strrchr(path, '/');
            if (slash == nullptr) {
                return false;
            }
            char dir[96];
            std::snprintf(dir, sizeof(dir), "%.*s", static_cast<int>(slash - path + 1), path);
            DIR *d = opendir(dir);
            if (d == nullptr) {
                return false;
            }
            bool found = false;
            while (const struct dirent *e = readdir(d)) {
                if (std::strcmp(e->d_name, slash + 1) == 0) {
                    found = true;
                    break;
                }
            }
            closedir(d);
            return found;
        }

        Written Rewrite(const char *path, const char *text, bool silent, Kind kind) {
            char json[1280];
            const int length = MakeJson(json, sizeof(json), text, silent, kind);
            if (length < 0) {
                return Written::Busy;   /* (not written, but still shown) */
            }
            FILE *f = fopen(path, "r+b");
            if (f == nullptr) {
                return Listed(path) ? Written::Busy : Written::Gone;
            }
            setvbuf(f, nullptr, _IONBF, 0);
            const bool sized = ftruncate(fileno(f), length) == 0;
            const bool ok = sized && fwrite(json, 1, length, f) == static_cast<size_t>(length);
            fclose(f);
            if (!ok) {
                HAZE_LOG("notify: notification update not written (size set: %d)", sized ? 1 : 0);
            }
            return Written::Yes;
        }

        /* ---- Progress --------------------------------------------------------------------- */

        void ProgressText(char *out, size_t size, u64 now) {
            const Strings &text = *g_batch.text;
            const Totals &totals = g_batch.direction == Direction::Receive ? g_batch.received : g_batch.sent;
            const bool warmed = g_batch.data_start_tick != 0 && armTicksToNs(now - g_batch.data_start_tick) >= SpeedWarmupNs && g_batch.speed != 0;
            const bool big_file = g_batch.file_name[0] != '\0' && g_batch.file_size != UINT64_MAX && g_batch.file_size >= ProgressFileMin;

            out[0] = '\0';
            /* The file's name first, then  Receiving · 41% · 244.4 MB/s  or  Receiving · 312 files · 85.2 MB/s */
            if (g_batch.file_name[0] != '\0') {
                AppendLine(out, size, "%s", g_batch.file_name);
            }
            AppendLine(out, size, "%s", g_batch.direction == Direction::Receive ? text.receiving : text.sending);
            if (big_file) {
                char percent[8];
                std::snprintf(percent, sizeof(percent), "%u%%", static_cast<u32>(std::min<u64>(g_batch.file_bytes * 100 / g_batch.file_size, 100)));
                AppendPart(out, size, percent);
            } else if (totals.files > 1) {
                char count[16], files[48];
                FormatCount(count, sizeof(count), totals.files);
                std::snprintf(files, sizeof(files), text.files_count, count);
                AppendPart(out, size, files);
            }
            if (warmed) {
                char speed[32];
                FormatSpeed(speed, sizeof(speed), g_batch.speed);
                AppendPart(out, size, speed);
            }

            /* 1.61 GB of 3.91 GB · 0:10 left  or  1.2 GB */
            if (big_file) {
                char done[24], total[24];
                FormatBytes(done, sizeof(done), g_batch.file_bytes);
                FormatBytes(total, sizeof(total), g_batch.file_size);
                AppendLine(out, size, text.bytes_of, done, total);
                if (warmed && g_batch.file_bytes < g_batch.file_size) {
                    char clock[24], left[64];
                    FormatClock(clock, sizeof(clock), (g_batch.file_size - g_batch.file_bytes + g_batch.speed - 1) / g_batch.speed);
                    std::snprintf(left, sizeof(left), text.time_left, clock);
                    AppendPart(out, size, left);
                }
            } else {
                /* 5.214 GB · 1:02 elapsed: no total to count down to (a host that doesn't give
                 * the size, as for a file of 4 GiB or more sent with SendObjectInfo, or many
                 * files), so the time so far, which moves every second the data does. */
                char amount[24];
                FormatBytes(amount, sizeof(amount), totals.bytes + g_batch.file_bytes);
                AppendLine(out, size, "%s", amount);
                if (g_batch.data_start_tick != 0) {
                    char clock[24], elapsed[64];
                    FormatClock(clock, sizeof(clock), armTicksToNs(now - g_batch.start_tick) / 1'000'000'000);
                    std::snprintf(elapsed, sizeof(elapsed), text.elapsed, clock);
                    AppendPart(out, size, elapsed);
                }
            }
        }

        /* All the data moved in this batch so far. */
        u64 MovedBytes() {
            return g_batch.received.bytes + g_batch.sent.bytes + g_batch.file_bytes;
        }

        /* Rewrites the progress notification, at most twice a second. Only while its file is
         * there: Ultrahand removes it when it is dismissed or expires (an Ultrahand that can't
         * update in place lets it expire), and it is not brought back. */
        void UpdateProgress(bool force = false) {
            if (!g_batch.active || !g_batch.progress_wanted) {
                return;
            }
            const u64 now = armGetSystemTick();
            const bool first = g_batch.progress_path[0] == '\0';
            if (!force && !first && armTicksToNs(now - g_batch.progress_tick) < ProgressIntervalNs) {
                return;
            }
            /* The first waits for the file's name (BeginFile), up to half a second, so it doesn't
             * show "Receiving" alone. */
            if (first && g_batch.file_name[0] == '\0' && armTicksToNs(now - g_batch.start_tick) < ProgressIntervalNs) {
                return;
            }

            /* Speed: bytes per second over the time since the last sample, smoothed. */
            const u64 moved = MovedBytes();
            const u64 elapsed_ns = armTicksToNs(now - g_batch.speed_tick);
            if (elapsed_ns >= 500'000'000 && moved >= g_batch.speed_bytes) {
                const u64 sample = (moved - g_batch.speed_bytes) * 1'000'000'000ull / elapsed_ns;
                g_batch.speed = g_batch.speed == 0 ? sample : (g_batch.speed * 6 + sample * 4) / 10;
                g_batch.speed_tick  = now;
                g_batch.speed_bytes = moved;
            }
            g_batch.progress_tick = now;

            char text[800];
            ProgressText(text, sizeof(text), now);

            /* The first: a new notification, with the file's name when one has started */
            if (first) {
                Post(text, true, Kind::Live, g_batch.progress_path, sizeof(g_batch.progress_path));
                if (g_batch.progress_path[0] == '\0') {
                    g_batch.progress_wanted = false;   /* (could not be written) */
                }
                return;
            }

            const Written written = Rewrite(g_batch.progress_path, text, true, Kind::Live);
            if (written == Written::Gone) {
                HAZE_LOG("notify: progress notification gone (dismissed)");
                g_batch.progress_wanted = false;
            } else if (written == Written::Busy) {
                g_batch.progress_tick = now - armNsToTicks(ProgressIntervalNs - 100'000'000);   /* (again in 0.1 s) */
            }
        }

        /* ---- Deletions and renames -------------------------------------------------------- */

        void EndChanges() {
            if (g_changes.deleted == 0 && g_changes.renamed == 0) {
                return;
            }
            const Changes changes = g_changes;
            g_changes = {};
            if (!Enabled()) {
                return;
            }
            const Strings &strings = Text();

            char text[800] = "";
            char count[16];
            /* The one left, when it has its name (else counted, as "1") */
            const char *deleted_name = nullptr;
            if (changes.deleted == 1) {
                for (size_t i = 0; i < NamedDeletes && i < changes.listed; ++i) {
                    if (changes.delete_hash[i] != 0) {
                        deleted_name = changes.deleted_name[i];
                        break;
                    }
                }
            }
            if (deleted_name != nullptr) {
                AppendLine(text, sizeof(text), strings.deleted_one, deleted_name);
            } else if (changes.deleted >= 1) {
                FormatCount(count, sizeof(count), changes.deleted);
                AppendLine(text, sizeof(text), strings.deleted_many, count);
            }
            if (changes.renamed == 1) {
                AppendLine(text, sizeof(text), strings.renamed_one, changes.renamed_from);
                AppendLine(text, sizeof(text), strings.renamed_to, changes.renamed_to);
            } else if (changes.renamed > 1) {
                FormatCount(count, sizeof(count), changes.renamed);
                AppendLine(text, sizeof(text), strings.renamed_many, count);
            }
            Post(text, true);
        }

    }

    /* Writes the icon once per start, when it is missing or not this build's icon, so it is
     * there for the overlay's notification too before this module has shown any. */
    void EnsureIcon() {
        if (g_icon_checked) {
            return;
        }
        g_icon_checked = true;
        if (!Exists(UltrahandDirectory)) {
            return;
        }

        char path[96];
        std::snprintf(path, sizeof(path), "%s%s.rgba", IconDirectory, AppName);

        if (IconIsCurrent(path)) {
            return;
        }

        mkdir(AssetsDirectory, 0777);
        mkdir(IconDirectory, 0777);
        FILE *f = fopen(path, "wb");
        if (f == nullptr) {
            return;
        }

        /* Expanded a few runs at a time, so no full-size image is needed in memory. */
        u8 chunk[1024];
        size_t used = 0;
        bool ok = true;
        for (size_t i = 0; ok && i + 5 <= sizeof(IconRuns); i += 5) {
            for (u32 n = 0; n < IconRuns[i]; n++) {
                if (used + 4 > sizeof(chunk)) {
                    ok = fwrite(chunk, 1, used, f) == used;
                    used = 0;
                }
                std::memcpy(chunk + used, IconRuns + i + 1, 4);
                used += 4;
            }
        }
        if (ok && used != 0) {
            ok = fwrite(chunk, 1, used, f) == used;
        }
        fclose(f);
        if (!ok) {
            remove(path);
        }
    }

    void OnUsbConfigured(UsbDeviceSpeed speed) {
        g_speed = speed;
    }

    void OnUsbDisconnected() {
        EndBatch();
        if (g_announced && !g_disconnect_pending) {
            g_disconnect_pending = true;
            g_disconnect_tick    = armGetSystemTick();
        }
    }

    u64 DisconnectPendingNs() {
        if (!g_disconnect_pending) {
            return 0;
        }
        const u64 elapsed = armTicksToNs(armGetSystemTick() - g_disconnect_tick);
        return elapsed >= DisconnectGraceNs ? 1 : DisconnectGraceNs - elapsed;
    }

    void ConfirmDisconnect() {
        if (!g_disconnect_pending) {
            return;
        }
        g_disconnect_pending = false;
        g_announced = false;
        if (Enabled()) {
            Post(Text().disconnected, false);
        }
    }

    void OnSessionOpened() {
        /* Back within the grace: it was a reset, not a disconnect. Nothing to show. */
        if (g_disconnect_pending) {
            g_disconnect_pending = false;
            return;
        }
        if (!g_announced) {
            g_announced = true;
            if (Enabled()) {
                const Strings &text = Text();
                const char *link = nullptr;
                switch (g_speed) {
                    case UsbDeviceSpeed_Full:  link = "USB 1.1"; break;
                    case UsbDeviceSpeed_High:  link = "USB 2.0"; break;
                    case UsbDeviceSpeed_Super: link = "USB 3.0"; break;
                    default:                   break;
                }
                char line[128];
                if (link != nullptr) {
                    std::snprintf(line, sizeof(line), text.connected_over, link);
                } else {
                    std::snprintf(line, sizeof(line), "%s", text.connected);
                }
                Post(line, false);
            }
        }
    }

    void OnTransferActivity(Direction direction) {
        const u64 now = armGetSystemTick();
        g_batch.direction = direction;
        if (!g_batch.active) {
            g_batch = {};
            g_batch.active     = true;
            g_batch.direction  = direction;
            g_batch.start_tick = now;
            g_batch.speed_tick = now;
            g_batch.file_size  = UINT64_MAX;
            /* The progress notification is written at the first file's start (or within a
             * second), so its first text already has the file's name and size. */
            if (Enabled()) {
                g_batch.text = std::addressof(Text());
                g_batch.progress_wanted = true;
            }
        }
        g_batch.last_tick = now;
    }

    void ExpectFileSize(u64 size) {
        g_expected_size = size;
    }

    void BeginFile(Direction direction, const char *path, u64 size) {
        const u64 expected = g_expected_size;
        g_expected_size = UINT64_MAX;
        if (!g_batch.active) {
            return;
        }
        g_batch.direction  = direction;
        g_batch.file_bytes = 0;
        g_batch.file_open  = true;
        if (path == nullptr || IsHostMetadataName(path)) {
            g_batch.file_name[0] = '\0';
            g_batch.file_size    = UINT64_MAX;
        } else {
            FormatName(g_batch.file_name, sizeof(g_batch.file_name), path);
            g_batch.file_size = size != UINT64_MAX ? size : expected;
        }
        UpdateProgress();
    }

    void FileProgress(u64 bytes) {
        if (!g_batch.active) {
            return;
        }
        g_batch.file_bytes = bytes;
        if (bytes != 0 && g_batch.data_start_tick == 0) {
            g_batch.data_start_tick = armGetSystemTick();
        }
        g_batch.last_tick = armGetSystemTick();
        UpdateProgress();
    }

    void CountFile(Direction direction) {
        if (g_batch.active) {
            (direction == Direction::Receive ? g_batch.received : g_batch.sent).files++;
        }
    }

    void CountBytes(Direction direction, u64 bytes) {
        if (g_batch.active) {
            (direction == Direction::Receive ? g_batch.received : g_batch.sent).bytes += bytes;
            /* The file's bytes are now in the totals. */
            g_batch.file_bytes = 0;
            g_batch.file_open  = false;
            const u64 now = armGetSystemTick();
            if (bytes != 0 && g_batch.data_start_tick == 0) {
                g_batch.data_start_tick = now;
            }
            g_batch.last_tick = now;
            UpdateProgress();
        }
    }

    void CountFailure() {
        if (g_batch.active) {
            g_batch.failures++;
            g_batch.file_open = false;
        }
    }

    void OnDeleted(const char *path, bool is_dir) {
        if (path == nullptr || (!is_dir && IsHostMetadataName(path))) {
            return;
        }
        if (g_changes.deleted == 0 && g_changes.renamed == 0) {
            g_changes = {};   /* (left from deletions that were all overwrites) */
        }
        g_changes.deleted++;
        if (g_changes.listed < MaxPendingDeletes) {
            const u32 i = g_changes.listed++;
            g_changes.delete_hash[i] = PathHash(path);
            if (i < NamedDeletes) {
                FormatName(g_changes.deleted_name[i], sizeof(g_changes.deleted_name[i]), path);
            }
        }
        g_changes.last_tick = armGetSystemTick();
    }

    void OnCreated(const char *path) {
        if (path == nullptr || g_changes.deleted == 0) {
            return;
        }
        const u32 hash = PathHash(path);
        for (u32 i = 0; i < g_changes.listed; ++i) {
            if (g_changes.delete_hash[i] == hash) {
                g_changes.delete_hash[i] = 0;
                g_changes.deleted--;
                return;
            }
        }
    }

    void OnRenamed(const char *from, const char *to) {
        if (from == nullptr || to == nullptr) {
            return;
        }
        if (g_changes.deleted == 0 && g_changes.renamed == 0) {
            g_changes = {};
        }
        if (g_changes.renamed++ == 0) {
            FormatName(g_changes.renamed_from, sizeof(g_changes.renamed_from), from);
            FormatName(g_changes.renamed_to, sizeof(g_changes.renamed_to), to);
        }
        g_changes.last_tick = armGetSystemTick();
    }

    void Poll() {
        const u64 now = armGetSystemTick();
        if (g_batch.active) {
            if (armTicksToNs(now - g_batch.last_tick) >= (g_batch.file_open ? QuietPeriodNs : BetweenFilesQuietNs)) {
                EndBatch();
            } else {
                UpdateProgress();
            }
        }
        if ((g_changes.deleted != 0 || g_changes.renamed != 0) && armTicksToNs(now - g_changes.last_tick) >= QuietPeriodNs) {
            EndChanges();
        }
    }

    void EndBatch() {
        EndChanges();
        if (!g_batch.active) {
            return;
        }
        g_batch.active = false;

        /* The progress notification still shown (not dismissed): it becomes the summary. */
        const bool shown = g_batch.progress_path[0] != '\0' && g_batch.progress_wanted;

        /* Turned off since the batch started: no summary, and the progress notification goes
         * (Ultrahand takes it down when its file is gone). */
        if (!Enabled()) {
            if (shown) {
                remove(g_batch.progress_path);
            }
            return;
        }
        const Strings &strings = g_batch.text != nullptr ? *g_batch.text : Text();

        char text[800] = "";
        if (g_batch.received.files != 0 || g_batch.received.bytes != 0) {
            AppendTotals(text, sizeof(text), strings.received_files, strings.received_file, strings.received_bytes, g_batch.received);
        }
        if (g_batch.sent.files != 0 || g_batch.sent.bytes != 0) {
            AppendTotals(text, sizeof(text), strings.sent_files, strings.sent_file, strings.sent_bytes, g_batch.sent);
        }
        if (text[0] == '\0') {
            std::snprintf(text, sizeof(text), "%s", g_batch.failures != 0 ? strings.transfer_failed : strings.transfer_ended);
        }

        /* in 12.4s · 113 MB/s: the average, all the data over all the time shown (approximate) */
        const u64 total_ns = armTicksToNs(g_batch.last_tick - g_batch.start_tick);
        char duration[24];
        FormatDuration(duration, sizeof(duration), total_ns);
        AppendLine(text, sizeof(text), strings.in_time, duration);
        const u64 moved = g_batch.received.bytes + g_batch.sent.bytes;
        const u64 average = total_ns >= 10'000'000   /* (under 10 ms: no meaningful rate) */
                          ? static_cast<u64>(static_cast<unsigned __int128>(moved) * 1'000'000'000u / total_ns) : 0;
        if (average != 0) {
            char speed[32];
            FormatSpeed(speed, sizeof(speed), average);
            AppendPart(text, sizeof(text), speed);
        }

        if (g_batch.failures != 0) {
            char count[16];
            FormatCount(count, sizeof(count), g_batch.failures);
            AppendLine(text, sizeof(text), strings.failed, count);
        }

        /* In place of the progress notification, which then times out (with the sound); one
         * of its own when that was dismissed. */
        Written written = shown ? Rewrite(g_batch.progress_path, text, false, Kind::Final) : Written::Gone;
        for (int tries = 0; written == Written::Busy && tries < 10; tries++) {
            svcSleepThread(30'000'000);   /* (Ultrahand reads it in a moment) */
            written = Rewrite(g_batch.progress_path, text, false, Kind::Final);
        }
        if (written != Written::Yes) {
            Post(text, false);
            if (written == Written::Busy) {
                remove(g_batch.progress_path);   /* (best effort: the live one goes) */
            }
        }
    }

}
