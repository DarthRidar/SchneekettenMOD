/*
 * SchneekettenMOD – Offline-Mod-Garage für SnowRunner auf der PS5
 * (Payload fuer ps5-payload-sdk)
 *
 * Läuft im Hintergrund. Sobald SnowRunner startet:
 *   1. Kill-Switch: Netzwerk-Schnittstellen abschalten (wie LAN-Kabel ziehen)
 *   2. Mods aus /data/SchneekettenMOD/mods/<ID>/ (und USB: SchneekettenMOD/mods/<ID>/) in den
 *      Mod-Ordner des Spiels bringen, Preise anpassen, info.json + userprofile
 *   3. PS5-Benachrichtigung
 * Wird das Spiel beendet, geht das Netzwerk wieder an.
 *
 * Oberfläche:  http://<PS5-IP>:9478/ (Browser oder Android-App).
 *
 * Dateien in /data/SchneekettenMOD/:
 *   inbox/ (ZIPs)     Mod-ZIPs zum Importieren (ebenso USB-Stick: / und /SchneekettenMOD/)
 *   mods/<ID>/       Garage: *.pak, name.txt, price.txt
 *   title.txt        andere Title-ID (Standard: PPSA04930)
 *   killswitch       Datei vorhanden = aktiv: "1" Schnittstellen aus, "2" nur Standard-Route weg, "3" Internet aus, aber mod.io erlaubt (Host-Routen ueber das Gateway)
 *   blockhosts.txt   Hostnamen (je Zeile) fuer Modus "3"; fest eingebaut: mod.io + PS5-Update-Blocklist; hier nur Zusaetze
 *   events.log       Ereignisprotokoll (Start/Spielende/Netzwerk/Signale/Abbruch-Erkennung)
 *   alive.txt        Lebenszeichen alle 10 s bzw. "sauber ..." nach regulaerem Ende
 *   mirror           vorhanden = im Spiel löschen, was nicht in der Garage ist
 *   last-sync.txt    Protokoll des letzten Abgleichs (pro Mod: kopiert / übersprungen / Warnungen)
 *   installed.txt    IDs, die beim letzten Spielstart wirklich eingespielt wurden
 *   diag-tree.txt    Verzeichnisbaum des Spiel-Mod-Ordners (Diagnose, entsteht während das Spiel läuft)
 *
 * Läuft dauerhaft weiter, bis "Beenden" in der Oberfläche gedrückt wird. Beim Beenden
 * (auch per SIGTERM) wird das Netzwerk wieder eingeschaltet.
 */
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>

#ifdef PS5_BUILD
#include <sys/types.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <net/route.h>
#include <netdb.h>
#include <sys/ioctl.h>
#include <sys/sockio.h>
#include <sys/sysctl.h>
typedef struct { char unused[45]; char message[3075]; } notify_request_t;
int sceNetCtlInit(void);
int sceNetCtlGetInfo(int code, void *info);   /* info = SceNetCtlInfo (Union, Zeichenketten ab Offset 0) */
int sceKernelSendNotificationRequest(int, notify_request_t *, size_t, int);
#endif

#include "ui.h"

#ifndef VERSION
#define VERSION "dev"   /* kommt aus der Datei VERSION (siehe Makefile) */
#endif
#define APPNAME   "SchneekettenMOD"
#define HTTP_PORT 9478
#define MAX_MODS  256

static char g_base[256]    = "/data/SchneekettenMOD";
static char g_sandbox[256] = "/mnt/sandbox";
static char g_usb[256]     = "/mnt/usb";
static char g_src0[300], g_tags[300], g_download0[512];
static char g_sources[3][320];
static char g_inbox[5][320];
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static volatile sig_atomic_t g_quit;   /* gesetzt durch "Beenden"-Knopf oder SIGTERM */
static FILE *g_rep;                    /* Abgleich-Protokoll, nur waehrend sync_all offen */

static volatile sig_atomic_t g_sig;    /* zuletzt empfangenes Signal (wird in der Hauptschleife protokolliert) */
static char g_lastnet[200];            /* zuletzt protokollierter Netzwerkzustand */
static int g_evfd = -1;                /* events.log, dauerhaft offen */
static char g_alive[320];              /* alive.txt: Lebenszeichen + Marker fuer sauberes Ende */

static void on_term(int sig) { g_sig = sig; g_quit = 1; }
static void on_ignored(int sig) { g_sig = sig; }
static void on_crash(int sig) {        /* nur async-signal-sichere Aufrufe */
  static const char m[] = "ABSTURZ: SchneekettenMOD hat ein Absturz-Signal erhalten (Signalnummer folgt)\n";
  if (g_evfd >= 0) {
    char b[16]; int n = 0, v = sig;
    char d[4]; int dn = 0;
    do { d[dn++] = (char)('0' + v % 10); v /= 10; } while (v && dn < 4);
    while (dn) b[n++] = d[--dn];
    b[n++] = '\n';
    if (write(g_evfd, m, sizeof m - 1) < 0) {}
    if (write(g_evfd, b, n) < 0) {}
  }
  signal(sig, SIG_DFL);
  raise(sig);
}
static void ev(const char *fmt, ...) {
  char line[400], ts[32];
  time_t t = time(NULL);
  struct tm tmv;
  localtime_r(&t, &tmv);
  strftime(ts, sizeof ts, "%d.%m. %H:%M:%S", &tmv);
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(line, sizeof line, fmt, ap);
  va_end(ap);
  char out[460];
  int n = snprintf(out, sizeof out, "%s  %s\n", ts, line);
  if (g_evfd >= 0 && n > 0) { if (write(g_evfd, out, (size_t)n) < 0) {} }
  printf("[SchneekettenMOD] %s\n", line);
  fflush(stdout);
}
#define REP(...) do { if (g_rep) fprintf(g_rep, __VA_ARGS__); } while (0)


/* ------------------------------------------------------------ Helfer */
static void notify(const char *fmt, ...) {
  char msg[512];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(msg, sizeof msg, fmt, ap);
  va_end(ap);
#ifdef PS5_BUILD
  notify_request_t req;
  memset(&req, 0, sizeof req);
  snprintf(req.message, sizeof req.message, APPNAME "\n%s", msg);
  sceKernelSendNotificationRequest(0, &req, sizeof req, 0);
#endif
  ev("%s", msg);
}

static int is_dir(const char *p)  { struct stat s; return stat(p, &s) == 0 && S_ISDIR(s.st_mode); }
static int is_file(const char *p) { struct stat s; return stat(p, &s) == 0 && S_ISREG(s.st_mode); }
static long long fsize(const char *p) { struct stat s; return stat(p, &s) == 0 ? (long long)s.st_size : -1; }

static int all_digits(const char *s) {
  if (!*s) return 0;
  for (; *s; s++) if (!isdigit((unsigned char)*s)) return 0;
  return 1;
}
static int valid_id(const char *s) { return all_digits(s) && strlen(s) <= 12; }

static int ends_with(const char *s, const char *suf) {
  size_t a = strlen(s), b = strlen(suf);
  return a >= b && strcasecmp(s + a - b, suf) == 0;
}

static int is_texture_pak(const char *n) {
  return !strncasecmp(n, "playstation_", 12) || !strncasecmp(n, "ps5", 3);
}
static int is_ps5_pak(const char *n) {
  return !strncasecmp(n, "playstation_5", 13) || !strncasecmp(n, "ps5", 3);
}
static int skip_pak(const char *n) {
  return !strcasecmp(n, "pc.pak") || !strncasecmp(n, "xbox", 4) || !strncasecmp(n, "initial.pak", 11);
}

static int mkdirs(const char *path) {
  char tmp[512];
  snprintf(tmp, sizeof tmp, "%s", path);
  for (char *p = tmp + 1; *p; p++)
    if (*p == '/') { *p = 0; mkdir(tmp, 0777); *p = '/'; }
  mkdir(tmp, 0777);
  return is_dir(tmp) ? 0 : -1;
}

static int copy_file(const char *src, const char *dst) {
  static char buf[1 << 20];
  int in = open(src, O_RDONLY);
  if (in < 0) return -1;
  int out = open(dst, O_WRONLY | O_CREAT | O_TRUNC, 0777);
  if (out < 0) { close(in); return -1; }
  int rc = 0;
  for (;;) {
    ssize_t n = read(in, buf, sizeof buf);
    if (n == 0) break;
    if (n < 0 || write(out, buf, n) != n) { rc = -1; break; }
  }
  close(in);
  if (close(out)) rc = -1;
  if (rc) unlink(dst);
  return rc;
}

static int write_text(const char *path, const char *text) {
  int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0777);
  if (fd < 0) return -1;
  size_t len = strlen(text);
  int rc = write(fd, text, len) == (ssize_t)len ? 0 : -1;
  close(fd);
  return rc;
}

static void read_line(const char *path, char *out, size_t n, const char *dflt) {
  snprintf(out, n, "%s", dflt);
  FILE *f = fopen(path, "r");
  if (!f) return;
  char line[160];
  if (fgets(line, sizeof line, f)) {
    size_t j = 0;
    for (size_t i = 0; line[i] && j + 1 < n; i++) {
      unsigned char c = (unsigned char)line[i];
      if (c >= 32 && c < 127 && c != '"' && c != '\\') out[j++] = (char)c;
    }
    while (j && out[j - 1] == ' ') j--;
    if (j) out[j] = 0; else snprintf(out, n, "%s", dflt);
  }
  fclose(f);
}

static void rm_tree(const char *path) {
  DIR *d = opendir(path);
  if (d) {
    struct dirent *e;
    while ((e = readdir(d))) {
      if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
      char p[768];
      snprintf(p, sizeof p, "%s/%s", path, e->d_name);
      if (is_dir(p)) rm_tree(p); else unlink(p);
    }
    closedir(d);
  }
  rmdir(path);
}

/* ------------------------------------------------------------ CRC32 + Inflate */
static uint32_t crc_tab[256];
static void crc_init(void) {
  for (uint32_t i = 0; i < 256; i++) {
    uint32_t c = i;
    for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
    crc_tab[i] = c;
  }
}
static uint32_t crc_upd(uint32_t crc, const unsigned char *p, size_t n) {
  crc = ~crc;
  while (n--) crc = crc_tab[(crc ^ *p++) & 255] ^ (crc >> 8);
  return ~crc;
}

typedef struct {
  FILE *in; long long left;
  unsigned char ibuf[65536]; size_t ipos, ilen;
  uint32_t bitbuf; int bitcnt;
  unsigned char win[32768]; unsigned wpos;
  FILE *out;                                  /* Ziel: Datei ... */
  unsigned char *mem; size_t mlen, mcap;      /* ... oder Speicher */
  uint32_t crc; long long total; int err;
} inf_t;

static void inf_flush(inf_t *s, const unsigned char *p, size_t n) {
  if (!n) return;
  s->crc = crc_upd(s->crc, p, n);
  s->total += n;
  if (s->out) { if (fwrite(p, 1, n, s->out) != n) s->err = 1; }
  else {
    if (s->mlen + n > s->mcap) { s->err = 1; return; }
    memcpy(s->mem + s->mlen, p, n);
    s->mlen += n;
  }
}
static int inf_byte(inf_t *s) {
  if (s->ipos == s->ilen) {
    size_t want = s->left < (long long)sizeof s->ibuf ? (size_t)s->left : sizeof s->ibuf;
    s->ilen = want ? fread(s->ibuf, 1, want, s->in) : 0;
    s->ipos = 0;
    s->left -= s->ilen;
    if (!s->ilen) { s->err = 1; return 0; }
  }
  return s->ibuf[s->ipos++];
}
static unsigned inf_bits(inf_t *s, int n) {
  while (s->bitcnt < n) { s->bitbuf |= (uint32_t)inf_byte(s) << s->bitcnt; s->bitcnt += 8; }
  unsigned v = s->bitbuf & ((1u << n) - 1);
  s->bitbuf >>= n; s->bitcnt -= n;
  return v;
}
static void inf_out(inf_t *s, unsigned char c) {
  s->win[s->wpos++] = c;
  if (s->wpos == sizeof s->win) { inf_flush(s, s->win, s->wpos); s->wpos = 0; }
}

typedef struct { short count[16]; short symbol[288]; } huff_t;

static int huff_build(huff_t *h, const short *length, int n) {
  short offs[16];
  memset(h->count, 0, sizeof h->count);
  for (int i = 0; i < n; i++) h->count[length[i]]++;
  if (h->count[0] == n) return 0;
  int left = 1;
  for (int len = 1; len < 16; len++) { left <<= 1; left -= h->count[len]; if (left < 0) return left; }
  offs[1] = 0;
  for (int len = 1; len < 15; len++) offs[len + 1] = offs[len] + h->count[len];
  for (int i = 0; i < n; i++) if (length[i]) h->symbol[offs[length[i]]++] = (short)i;
  return left;
}
static int huff_dec(inf_t *s, const huff_t *h) {
  int code = 0, first = 0, index = 0;
  for (int len = 1; len < 16; len++) {
    code |= (int)inf_bits(s, 1);
    int count = h->count[len];
    if (code - count < first) return h->symbol[index + (code - first)];
    index += count; first += count; first <<= 1; code <<= 1;
    if (s->err) return -1;
  }
  return -1;
}
static void inf_codes(inf_t *s, const huff_t *lc, const huff_t *dc) {
  static const short lens[29] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
  static const short lext[29] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
  static const short dists[30] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
  static const short dext[30] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};
  while (!s->err) {
    int sym = huff_dec(s, lc);
    if (sym < 0) { s->err = 1; return; }
    if (sym < 256) inf_out(s, (unsigned char)sym);
    else if (sym == 256) return;
    else {
      sym -= 257;
      if (sym >= 29) { s->err = 1; return; }
      int len = lens[sym] + (int)inf_bits(s, lext[sym]);
      int ds = huff_dec(s, dc);
      if (ds < 0 || ds >= 30) { s->err = 1; return; }
      unsigned dist = dists[ds] + inf_bits(s, dext[ds]);
      if ((long long)dist > s->total + s->wpos) { s->err = 1; return; }
      while (len--) inf_out(s, s->win[(s->wpos - dist) & 32767]);
    }
  }
}
static void inflate_run(inf_t *s) {
  static huff_t fl, fd; static int fixed_ready;
  if (!fixed_ready) {
    short l[288]; int i;
    for (i = 0; i < 144; i++) l[i] = 8;
    for (; i < 256; i++) l[i] = 9;
    for (; i < 280; i++) l[i] = 7;
    for (; i < 288; i++) l[i] = 8;
    huff_build(&fl, l, 288);
    for (i = 0; i < 30; i++) l[i] = 5;
    huff_build(&fd, l, 30);
    fixed_ready = 1;
  }
  int last;
  do {
    last = (int)inf_bits(s, 1);
    int type = (int)inf_bits(s, 2);
    if (type == 0) {
      s->bitbuf = 0; s->bitcnt = 0;
      unsigned len = (unsigned)inf_byte(s); len |= (unsigned)inf_byte(s) << 8;
      unsigned nlen = (unsigned)inf_byte(s); nlen |= (unsigned)inf_byte(s) << 8;
      if ((len ^ 0xffff) != nlen) s->err = 1;
      while (len-- && !s->err) inf_out(s, (unsigned char)inf_byte(s));
    } else if (type == 1) inf_codes(s, &fl, &fd);
    else if (type == 2) {
      static const short order[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
      short l[320]; huff_t lc, dc;
      int nlen = (int)inf_bits(s, 5) + 257, ndist = (int)inf_bits(s, 5) + 1, ncode = (int)inf_bits(s, 4) + 4, i;
      if (nlen > 286 || ndist > 30) { s->err = 1; break; }
      for (i = 0; i < ncode; i++) l[order[i]] = (short)inf_bits(s, 3);
      for (; i < 19; i++) l[order[i]] = 0;
      if (huff_build(&lc, l, 19)) { s->err = 1; break; }
      for (i = 0; i < nlen + ndist && !s->err; ) {
        int sym = huff_dec(s, &lc);
        if (sym < 0) { s->err = 1; break; }
        if (sym < 16) l[i++] = (short)sym;
        else {
          int len = 0, rep;
          if (sym == 16) { if (!i) { s->err = 1; break; } len = l[i - 1]; rep = 3 + (int)inf_bits(s, 2); }
          else if (sym == 17) rep = 3 + (int)inf_bits(s, 3);
          else rep = 11 + (int)inf_bits(s, 7);
          if (i + rep > nlen + ndist) { s->err = 1; break; }
          while (rep--) l[i++] = (short)len;
        }
      }
      if (s->err || !l[256]) { s->err = 1; break; }
      int e1 = huff_build(&lc, l, nlen);
      if (e1 && (e1 < 0 || nlen != lc.count[0] + lc.count[1])) { s->err = 1; break; }
      int e2 = huff_build(&dc, l + nlen, ndist);
      if (e2 && (e2 < 0 || ndist != dc.count[0] + dc.count[1])) { s->err = 1; break; }
      inf_codes(s, &lc, &dc);
    } else s->err = 1;
  } while (!last && !s->err);
  inf_flush(s, s->win, s->wpos);
  s->wpos = 0;
}

/* ------------------------------------------------------------ ZIP lesen */
typedef struct {
  char name[512]; int method, flags; uint32_t crc, csize, usize, lo, dostime;
} zent_t;
typedef struct { FILE *f; unsigned char *cd; size_t cdlen, pos; int count, idx; } zip_t;

static uint16_t rd16(const unsigned char *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t rd32(const unsigned char *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void wr16(unsigned char *p, unsigned v) { p[0] = v & 255; p[1] = (v >> 8) & 255; }
static void wr32(unsigned char *p, uint32_t v) { wr16(p, v & 0xffff); wr16(p + 2, v >> 16); }

static int zip_open(zip_t *z, const char *path) {
  static unsigned char tail[65557];
  memset(z, 0, sizeof *z);
  z->f = fopen(path, "rb");
  if (!z->f) return -1;
  fseeko(z->f, 0, SEEK_END);
  long long size = ftello(z->f);
  size_t tl = size < (long long)sizeof tail ? (size_t)size : sizeof tail;
  fseeko(z->f, size - (long long)tl, SEEK_SET);
  if (tl < 22 || fread(tail, 1, tl, z->f) != tl) goto bad;
  long e = -1;
  for (long i = (long)tl - 22; i >= 0; i--) if (rd32(tail + i) == 0x06054b50) { e = i; break; }
  if (e < 0) goto bad;
  z->count = rd16(tail + e + 10);
  z->cdlen = rd32(tail + e + 12);
  uint32_t off = rd32(tail + e + 16);
  if (off == 0xffffffffu || z->cdlen > (64u << 20)) goto bad;
  z->cd = malloc(z->cdlen + 1);
  fseeko(z->f, off, SEEK_SET);
  if (!z->cd || fread(z->cd, 1, z->cdlen, z->f) != z->cdlen) goto bad;
  return 0;
bad:
  if (z->cd) free(z->cd);
  fclose(z->f);
  z->f = NULL; z->cd = NULL;
  return -1;
}
static void zip_close(zip_t *z) { if (z->cd) free(z->cd); if (z->f) fclose(z->f); z->cd = NULL; z->f = NULL; }
static void zip_rewind(zip_t *z) { z->pos = 0; z->idx = 0; }

static int zip_next(zip_t *z, zent_t *e) {
  if (z->idx >= z->count || z->pos + 46 > z->cdlen || rd32(z->cd + z->pos) != 0x02014b50) return 0;
  const unsigned char *p = z->cd + z->pos;
  unsigned nl = rd16(p + 28), xl = rd16(p + 30), cl = rd16(p + 32);
  if (z->pos + 46 + nl > z->cdlen) return 0;
  e->flags = rd16(p + 8); e->method = rd16(p + 10); e->dostime = rd32(p + 12);
  e->crc = rd32(p + 16); e->csize = rd32(p + 20); e->usize = rd32(p + 24); e->lo = rd32(p + 42);
  size_t n = nl < sizeof e->name - 1 ? nl : sizeof e->name - 1;
  memcpy(e->name, p + 46, n);
  e->name[n] = 0;
  z->pos += 46 + nl + xl + cl;
  z->idx++;
  return 1;
}
static int zip_seek_data(zip_t *z, const zent_t *e) {
  unsigned char lh[30];
  fseeko(z->f, e->lo, SEEK_SET);
  if (fread(lh, 1, 30, z->f) != 30 || rd32(lh) != 0x04034b50) return -1;
  return fseeko(z->f, (long long)e->lo + 30 + rd16(lh + 26) + rd16(lh + 28), SEEK_SET);
}
/* Eintrag entpacken: in Datei (out) oder Speicher (mem/mcap). Rückgabe 0 = ok. */
static int zip_extract(zip_t *z, const zent_t *e, FILE *out, unsigned char *mem, size_t mcap, size_t *mlen) {
  static inf_t s;
  if (zip_seek_data(z, e)) return -1;
  s.ipos = s.ilen = 0; s.bitbuf = 0; s.bitcnt = 0; s.wpos = 0;
  s.in = z->f; s.left = e->csize; s.out = out; s.mem = mem; s.mcap = mcap; s.mlen = 0;
  s.crc = 0; s.total = 0; s.err = 0;
  if (e->method == 0) {
    while (s.left > 0 && !s.err) {
      size_t want = s.left < (long long)sizeof s.ibuf ? (size_t)s.left : sizeof s.ibuf;
      size_t n = fread(s.ibuf, 1, want, z->f);
      if (!n) { s.err = 1; break; }
      inf_flush(&s, s.ibuf, n);
      s.left -= n;
    }
  } else if (e->method == 8) inflate_run(&s);
  else return -1;
  if (mlen) *mlen = s.mlen;
  return (s.err || s.crc != e->crc || (uint32_t)s.total != e->usize) ? -1 : 0;
}

static const char *base_name(const char *p) {
  const char *b = p;
  for (; *p; p++) if (*p == '/' || *p == '\\') b = p + 1;
  return b;
}

/* ------------------------------------------------------------ Preise */
/* price.txt: "orig" | "free" | "pct:N" | "fix:N" */
static void read_price(const char *moddir, char *out, size_t n) {
  char p[768];
  snprintf(p, sizeof p, "%s/price.txt", moddir);
  read_line(p, out, n, "orig");
  if (strcmp(out, "free") && strncmp(out, "pct:", 4) && strncmp(out, "fix:", 4)) snprintf(out, n, "orig");
}

static int is_truck_xml(const char *path) {
  char t[512]; size_t j = 0;
  for (; *path && j + 1 < sizeof t; path++) t[j++] = *path == '\\' ? '/' : (char)tolower((unsigned char)*path);
  t[j] = 0;
  const char *p = t;
  if (!strncmp(p, "[media]/", 8)) p += 8;
  if (strncmp(p, "classes/trucks/", 15)) return 0;
  return strchr(p + 15, '/') == NULL;
}

/* Ersetzt alle Price="N". Rückgabe: neuer Puffer (malloc), *outlen. */
static unsigned char *patch_prices(const unsigned char *in, size_t len, const char *price, int truck, size_t *outlen) {
  unsigned char *out = malloc(len + len / 4 + 64);
  if (!out) return NULL;
  size_t cap = len + len / 4 + 64, o = 0, i = 0;
  long val = strchr(price, ':') ? atol(strchr(price, ':') + 1) : 0;
  while (i < len) {
    if (len - i > 7 && !memcmp(in + i, "Price=\"", 7) && (i == 0 || !isalnum(in[i - 1])) && isdigit(in[i + 7])) {
      size_t k = i + 7; long old = 0;
      while (k < len && isdigit(in[k])) { if (old < 100000000) old = old * 10 + (in[k] - '0'); k++; }
      if (k < len && in[k] == '"') {
        long nv = old;
        if (!strcmp(price, "free")) nv = 0;
        else if (price[0] == 'p') nv = (old * val + 50) / 100;
        else if (price[0] == 'f') nv = truck ? val : 0;
        if (o + 32 > cap) break;
        o += (size_t)snprintf((char *)out + o, 32, "Price=\"%ld\"", nv);
        i = k + 1;
        continue;
      }
    }
    if (o + 1 > cap) break;
    out[o++] = in[i++];
  }
  *outlen = o;
  return out;
}

/* Mod-.pak mit geänderten Preisen neu schreiben (XML unkomprimiert, Rest 1:1). */
static int patch_pak(const char *src, const char *dst, const char *price) {
  zip_t z; zent_t e;
  if (zip_open(&z, src)) return -1;
  FILE *out = fopen(dst, "wb");
  if (!out) { zip_close(&z); return -1; }
  static unsigned char xml[8 << 20], buf[1 << 16];
  unsigned char *cd = malloc(z.cdlen + (size_t)z.count * 8 + 64);
  size_t cdn = 0; int n = 0, rc = cd ? 0 : -1;
  while (!rc && zip_next(&z, &e)) {
    size_t nl = strlen(e.name);
    unsigned char *data = NULL; size_t dlen = 0; int patched = 0;
    uint32_t crc = e.crc, csize = e.csize, usize = e.usize; int method = e.method;
    if (ends_with(e.name, ".xml") && e.usize <= sizeof xml) {
      size_t xl = 0;
      if (zip_extract(&z, &e, NULL, xml, sizeof xml, &xl)) { rc = -1; break; }
      data = patch_prices(xml, xl, price, is_truck_xml(e.name), &dlen);
      if (!data) { rc = -1; break; }
      patched = 1; method = 0; csize = usize = (uint32_t)dlen; crc = crc_upd(0, data, dlen);
    }
    long long lo = ftello(out);
    unsigned char lh[30] = {0};
    wr32(lh, 0x04034b50); wr16(lh + 4, 20); wr16(lh + 6, e.flags & 0x800); wr16(lh + 8, method);
    wr32(lh + 10, e.dostime); wr32(lh + 14, crc); wr32(lh + 18, csize); wr32(lh + 22, usize); wr16(lh + 26, (unsigned)nl);
    fwrite(lh, 1, 30, out); fwrite(e.name, 1, nl, out);
    if (patched) { fwrite(data, 1, dlen, out); free(data); }
    else {
      if (zip_seek_data(&z, &e)) { rc = -1; break; }
      for (uint32_t left = e.csize; left; ) {
        size_t want = left < sizeof buf ? left : sizeof buf, got = fread(buf, 1, want, z.f);
        if (!got || fwrite(buf, 1, got, out) != got) { rc = -1; break; }
        left -= (uint32_t)got;
      }
    }
    unsigned char *c = cd + cdn;
    memset(c, 0, 46);
    wr32(c, 0x02014b50); wr16(c + 4, 20); wr16(c + 6, 20); wr16(c + 8, e.flags & 0x800); wr16(c + 10, method);
    wr32(c + 12, e.dostime); wr32(c + 16, crc); wr32(c + 20, csize); wr32(c + 24, usize); wr16(c + 28, (unsigned)nl);
    wr32(c + 42, (uint32_t)lo);
    memcpy(c + 46, e.name, nl);
    cdn += 46 + nl; n++;
  }
  if (!rc) {
    long long cdoff = ftello(out);
    unsigned char eo[22] = {0};
    wr32(eo, 0x06054b50); wr16(eo + 8, (unsigned)n); wr16(eo + 10, (unsigned)n); wr32(eo + 12, (uint32_t)cdn); wr32(eo + 16, (uint32_t)cdoff);
    if (fwrite(cd, 1, cdn, out) != cdn || fwrite(eo, 1, 22, out) != 22) rc = -1;
  }
  free(cd);
  if (fclose(out)) rc = -1;
  zip_close(&z);
  if (rc) unlink(dst);
  return rc;
}

/* ------------------------------------------------------------ Abgleich */
static int sync_mod(const char *srcdir, const char *dstdir, const char *id, int *no_ps5, int *valid) {
  *valid = 0;
  DIR *d = opendir(srcdir);
  if (!d) return -1;
  char price[32], name[100], dflt[40], p[768];
  read_price(srcdir, price, sizeof price);
  snprintf(dflt, sizeof dflt, "Mod %s", id);
  snprintf(p, sizeof p, "%s/name.txt", srcdir);
  read_line(p, name, sizeof name, dflt);
  REP("\n[%s] %s  (Preis: %s)\n", id, name, price);

  int copied = 0, has_ps5 = 0, paks = 0, texpaks = 0, made = 0;
  struct dirent *e;
  while ((e = readdir(d))) {
    if (!ends_with(e->d_name, ".pak")) continue;
    if (skip_pak(e->d_name)) { REP("  - %s  uebersprungen (pc/xbox/initial.pak)\n", e->d_name); continue; }
    char s[768], t[768], tagp[768], want[64], have[64];
    snprintf(s, sizeof s, "%s/%s", srcdir, e->d_name);
    snprintf(t, sizeof t, "%s/%s", dstdir, e->d_name);
    if (!is_file(s)) continue;
    paks++;
    if (is_ps5_pak(e->d_name)) has_ps5 = 1;
    /* Zielordner erst anlegen, wenn wirklich etwas einzuspielen ist */
    if (!made) { if (mkdirs(dstdir)) { closedir(d); return -1; } made = 1; }
    if (is_texture_pak(e->d_name)) {
      texpaks++;
      if (fsize(s) == fsize(t)) { REP("  = %s  unveraendert (%lld Bytes)\n", e->d_name, fsize(s)); continue; }
      if (copy_file(s, t)) { REP("  ! %s  KOPIEREN FEHLGESCHLAGEN\n", e->d_name); closedir(d); return -1; }
      REP("  + %s  Textur kopiert (%lld Bytes)\n", e->d_name, fsize(s));
      copied++;
      continue;
    }
    snprintf(tagp, sizeof tagp, "%s/%s_%s.tag", g_tags, id, e->d_name);
    snprintf(want, sizeof want, "%s;%lld", price, fsize(s));
    read_line(tagp, have, sizeof have, "");
    if (!strcmp(want, have) && is_file(t)) { REP("  = %s  unveraendert (Preis %s)\n", e->d_name, price); continue; }
    int rc = strcmp(price, "orig") ? patch_pak(s, t, price) : copy_file(s, t);
    if (rc) { REP("  ! %s  KOPIEREN/PREIS-PATCH FEHLGESCHLAGEN\n", e->d_name); closedir(d); return -1; }
    write_text(tagp, want);
    REP("  + %s  kopiert (%lld Bytes, Preis %s)\n", e->d_name, fsize(s), price);
    copied++;
  }
  closedir(d);
  if (!paks) { REP("  ! Keine einspielbaren .pak-Dateien in der Garage - Mod wird NICHT eingespielt.\n"); return 0; }
  if (!has_ps5) { (*no_ps5)++; REP("  ! Keine PS5-Texturen (playstation_5.pak) vorhanden.\n"); }
  if (paks == texpaks) REP("  ! Hinweis: nur Textur-Paks, kein weiteres Mod-Pak - der Truck selbst fehlt moeglicherweise.\n");

  /* Logo: logo.txt (5 Zeilen: filename, original, 320x180, 640x360, 1280x720) -> "logo"-Objekt wie bei mod.io */
  char logo[1700] = "";
  {
    char lp[800], u[5][320];
    int nu = 0;
    snprintf(lp, sizeof lp, "%s/logo.txt", srcdir);
    FILE *lf = fopen(lp, "r");
    if (lf) {
      char ln[330];
      while (nu < 5 && fgets(ln, sizeof ln, lf)) {
        size_t l = strlen(ln);
        while (l && (ln[l - 1] == '\n' || ln[l - 1] == '\r')) ln[--l] = 0;
        snprintf(u[nu++], 320, "%s", ln);
      }
      fclose(lf);
    }
    if (nu == 5) snprintf(logo, sizeof logo, ",\"logo\":{\"filename\":\"%s\",\"original\":\"%s\",\"thumb_320x180\":\"%s\",\"thumb_640x360\":\"%s\",\"thumb_1280x720\":\"%s\"}", u[0], u[1], u[2], u[3], u[4]);
  }
  char json[2400];
  long long now_s = (long long)time(NULL);
  snprintf(json, sizeof json,
           "{\"id\":%s,\"mod_id\":%s,\"status\":1,\"visible\":1,\"name\":\"%s\","
           "\"name_id\":\"mod-%s\",\"description_plain\":\"Offline mod.io pack\","
           "\"date_added\":%lld,\"date_updated\":%lld,\"date_live\":%lld%s}", id, id, name, id, now_s, now_s, now_s, logo);
  snprintf(p, sizeof p, "%s/info.json", dstdir);
  if (write_text(p, json)) { REP("  ! info.json nicht schreibbar\n"); return -1; }
  *valid = 1;
  return copied;
}

static int in_list(char ids[][16], int n, const char *id) {
  for (int i = 0; i < n; i++) if (!strcmp(ids[i], id)) return 1;
  return 0;
}

static void sync_all(const char *download0, char *summary, size_t sn) {
  char modio[640], mods[700], p[1024];
  snprintf(modio, sizeof modio, "%s/Mods/.modio", download0);
  snprintf(mods, sizeof mods, "%s/mods", modio);
  if (mkdirs(mods)) { notify("Fehler: Mod-Ordner nicht anlegbar"); return; }

  snprintf(p, sizeof p, "%s/last-sync.txt", g_base);
  g_rep = fopen(p, "w");
  time_t now_t = time(NULL);
  REP("Abgleich: %s", ctime(&now_t));

  static char src_ids[MAX_MODS][16];
  static char inst[MAX_MODS * 14 + 8];
  inst[0] = 0;
  int nsrc = 0, copied = 0, errors = 0, no_ps5 = 0;
  for (int si = 0; si < 3; si++) {
    DIR *d = opendir(g_sources[si]);
    if (!d) continue;
    struct dirent *e;
    while ((e = readdir(d))) {
      if (!valid_id(e->d_name) || in_list(src_ids, nsrc, e->d_name) || nsrc >= MAX_MODS) continue;
      char s[640], t[768];
      snprintf(s, sizeof s, "%s/%s", g_sources[si], e->d_name);
      snprintf(t, sizeof t, "%s/%s", mods, e->d_name);
      if (!is_dir(s)) continue;
      int valid = 0;
      int rc = sync_mod(s, t, e->d_name, &no_ps5, &valid);
      if (rc < 0) { errors++; continue; }
      copied += rc;
      snprintf(src_ids[nsrc++], 16, "%s", e->d_name);
      if (valid) { size_t k = strlen(inst); snprintf(inst + k, sizeof inst - k, "|%s", e->d_name); }
    }
    closedir(d);
  }

  snprintf(p, sizeof p, "%s/mirror", g_base);
  int mirror = is_file(p), total = 0, removed = 0;
  static char subs[MAX_MODS * 14 + 8], deps[MAX_MODS * 20 + 8];
  subs[0] = deps[0] = 0;
  DIR *d = opendir(mods);
  if (d) {
    struct dirent *e;
    while ((e = readdir(d))) {
      if (!valid_id(e->d_name)) continue;
      snprintf(p, sizeof p, "%s/%s", mods, e->d_name);
      if (!is_dir(p)) continue;
      if (mirror && !in_list(src_ids, nsrc, e->d_name)) { rm_tree(p); removed++; continue; }
      /* nur Mods mit gueltiger info.json anmelden - leere Ordner erzeugen schwarze Geister-Kacheln */
      snprintf(p, sizeof p, "%s/%s/info.json", mods, e->d_name);
      if (!is_file(p)) { REP("\n[%s] im Spiel ohne info.json - wird nicht angemeldet\n", e->d_name); continue; }
      if (total >= MAX_MODS) continue;
      size_t a = strlen(subs), b = strlen(deps);
      snprintf(subs + a, sizeof subs - a, "%s%s", total ? "," : "", e->d_name);
      snprintf(deps + b, sizeof deps - b, "%s\"%s\":[]", total ? "," : "", e->d_name);
      total++;
    }
    closedir(d);
  }
  static char prof[sizeof subs + sizeof deps + 128];
  snprintf(prof, sizeof prof,
           "{\"Saves\":[{\"modio\":{\"authenticated\":true,\"subscriptions\":[%s],\"dependencies\":{%s}}}]}", subs, deps);
  snprintf(p, sizeof p, "%s/userprofile", modio);
  if (write_text(p, prof)) { errors++; REP("\n! userprofile nicht schreibbar\n"); }
  REP("\nuserprofile: %s\n", prof);

  /* merken, was zuletzt wirklich eingespielt wurde (die Oberflaeche liest das auch bei beendetem Spiel) */
  snprintf(p, sizeof p, "%s/installed.txt", g_base);
  write_text(p, inst);

  char msg[256];
  int k = snprintf(msg, sizeof msg, "%d Mod(s) bereit, %d Datei(en) aktualisiert", total, copied);
  if (removed) k += snprintf(msg + k, sizeof msg - k, ", %d entfernt", removed);
  if (no_ps5)  k += snprintf(msg + k, sizeof msg - k, ", %d ohne PS5-Texturen", no_ps5);
  if (errors)  k += snprintf(msg + k, sizeof msg - k, ", %d Fehler", errors);
  REP("\nErgebnis: %s\n", msg);
  if (g_rep) { fclose(g_rep); g_rep = NULL; }
  notify("%s", msg);
  if (summary) snprintf(summary, sn, "%s", msg);
}

/* Diagnose: Verzeichnisbaum des Spiel-Mod-Ordners (zeigt u.a. ob/wo das Spiel Vorschaubilder cached) */
static void dump_walk(FILE *f, const char *dir, int depth, int *cnt) {
  if (depth > 5 || *cnt > 800) return;
  DIR *d = opendir(dir);
  if (!d) return;
  struct dirent *e;
  while ((e = readdir(d))) {
    if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
    char p[1024];
    snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
    struct stat st;
    if (stat(p, &st)) continue;
    fprintf(f, "%*s%s%s  %lld\n", depth * 2, "", e->d_name, S_ISDIR(st.st_mode) ? "/" : "", (long long)st.st_size);
    (*cnt)++;
    if (S_ISDIR(st.st_mode)) dump_walk(f, p, depth + 1, cnt);
  }
  closedir(d);
}
static void dump_tree(void) {
  char root[640], p[640];
  snprintf(root, sizeof root, "%s/Mods", g_download0);
  snprintf(p, sizeof p, "%s/diag-tree.txt", g_base);
  FILE *f = fopen(p, "w");
  if (!f) return;
  int cnt = 0;
  fprintf(f, "Mod-Ordner des Spiels (%s):\n", root);
  dump_walk(f, root, 0, &cnt);
  fclose(f);
}

/* ------------------------------------------------------------ Kill-Switch */
#ifdef PS5_BUILD
static struct { char name[IFNAMSIZ]; struct sockaddr_in addr, mask; int has_addr; } g_down[8];
static int g_ndown;

static int if_ioctl(unsigned long req, struct ifreq *ifr) {
  int s = socket(AF_INET, SOCK_DGRAM, 0);
  if (s < 0) return -1;
  int rc = ioctl(s, req, ifr);
  close(s);
  return rc;
}
static int if_set(const char *name, int up) {
  struct ifreq ifr;
  memset(&ifr, 0, sizeof ifr);
  strncpy(ifr.ifr_name, name, IFNAMSIZ - 1);
  if (if_ioctl(SIOCGIFFLAGS, &ifr)) return -1;
  if (up) ifr.ifr_flags |= IFF_UP; else ifr.ifr_flags &= ~IFF_UP;
  return if_ioctl(SIOCSIFFLAGS, &ifr);
}
static int if_has_addr(const char *name) {
  struct ifaddrs *ifa, *i; int found = 0;
  if (getifaddrs(&ifa)) return 0;
  for (i = ifa; i; i = i->ifa_next)
    if (i->ifa_name && !strcmp(i->ifa_name, name) && i->ifa_addr && i->ifa_addr->sa_family == AF_INET) found = 1;
  freeifaddrs(ifa);
  return found;
}
/* Beim Abschalten loescht der Kernel die Standard-Route. Ohne sie geht nach dem
 * Wieder-Einschalten nichts ausser dem eigenen Teilnetz - deshalb merken wir uns
 * das Gateway und tragen es danach selbst wieder ein. */
static struct in_addr g_gw;
static int g_has_gw;

#define RT_ALIGN(sa) ((sa)->sa_len ? (1 + (((sa)->sa_len - 1) | (sizeof(long) - 1))) : sizeof(long))

static int find_default_gw(struct in_addr *out) {
  int mib[6] = { CTL_NET, PF_ROUTE, 0, AF_INET, NET_RT_FLAGS, RTF_GATEWAY };
  size_t len = 0;
  if (sysctl(mib, 6, NULL, &len, NULL, 0) < 0 || !len) return -1;
  char *buf = malloc(len);
  if (!buf) return -1;
  if (sysctl(mib, 6, buf, &len, NULL, 0) < 0) { free(buf); return -1; }
  int found = -1;
  for (char *p = buf; p + sizeof(struct rt_msghdr) <= buf + len && found < 0; ) {
    struct rt_msghdr *rtm = (struct rt_msghdr *)p;
    if (rtm->rtm_msglen < sizeof *rtm) break;
    struct sockaddr *rti[RTAX_MAX], *sa = (struct sockaddr *)(rtm + 1);
    memset(rti, 0, sizeof rti);
    for (int k = 0; k < RTAX_MAX; k++)
      if (rtm->rtm_addrs & (1 << k)) { rti[k] = sa; sa = (struct sockaddr *)((char *)sa + RT_ALIGN(sa)); }
    struct sockaddr_in *dst = (struct sockaddr_in *)rti[RTAX_DST];
    struct sockaddr_in *gw  = (struct sockaddr_in *)rti[RTAX_GATEWAY];
    struct sockaddr_in *msk = (struct sockaddr_in *)rti[RTAX_NETMASK];
    if (dst && gw && dst->sin_family == AF_INET && gw->sin_family == AF_INET &&
        dst->sin_addr.s_addr == 0 && (!msk || msk->sin_len <= 8 || msk->sin_addr.s_addr == 0)) {
      *out = gw->sin_addr;
      found = 0;
    }
    p += rtm->rtm_msglen;
  }
  free(buf);
  return found;
}

static int route_msg(int type, struct in_addr gw) {
  int s = socket(PF_ROUTE, SOCK_RAW, AF_INET);
  if (s < 0) return -1;
  struct { struct rt_msghdr h; struct sockaddr_in dst, gw, mask; } m;
  memset(&m, 0, sizeof m);
  m.h.rtm_msglen = sizeof m;
  m.h.rtm_version = RTM_VERSION;
  m.h.rtm_type = type;
  m.h.rtm_flags = RTF_UP | RTF_GATEWAY | RTF_STATIC;
  m.h.rtm_addrs = RTA_DST | RTA_GATEWAY | RTA_NETMASK;
  m.h.rtm_pid = getpid();
  m.h.rtm_seq = 1;
  m.dst.sin_len = m.gw.sin_len = m.mask.sin_len = sizeof(struct sockaddr_in);
  m.dst.sin_family = m.gw.sin_family = m.mask.sin_family = AF_INET;
  m.gw.sin_addr = gw;
  ssize_t rc = write(s, &m, sizeof m);
  int err = errno;
  close(s);
  /* EEXIST beim Hinzufuegen: ist schon da; ESRCH beim Loeschen: war schon weg */
  return (rc == (ssize_t)sizeof m || (type == RTM_ADD && err == EEXIST) || (type == RTM_DELETE && err == ESRCH)) ? 0 : -(err ? err : 1);
}
static int route_add_default(struct in_addr gw) { return route_msg(RTM_ADD, gw); }
static int route_del_default(struct in_addr gw) { return route_msg(RTM_DELETE, gw); }

static int g_mode;   /* 1 = Schnittstellen abschalten, 2 = nur Standard-Route entfernen, 3 = nur einzelne Hosts sperren */

/* Modus 3: Gezielte Sperre. Fuer die Ziel-IPs bestimmter Hosts (Standard: mod.io) wird eine
 * Reject-Host-Route auf Loopback eingetragen. Alles andere (Heimnetz, Internet, andere
 * Payloads, PSN) bleibt unberuehrt - es werden weder Schnittstellen noch die Standard-Route angefasst. */
#define MAX_BLOCK 256
typedef struct { struct in_addr ip[MAX_BLOCK]; int n; } blockset_t;
static blockset_t g_game_set;   /* Modus 3: erlaubte mod.io-Hosts (Host-Routen ueber das Gateway), nur waehrend das Spiel laeuft */
static blockset_t g_upd_set;    /* Update-Schutz: PS5-Update-Server, dauerhaft */

/* allow=0: Reject-Route (Ziel gesperrt); allow=1: Host-Route ueber das Gateway g_gw (Ziel erreichbar, auch ohne Standard-Route) */
static int host_route(int type, struct in_addr ip, int allow) {
  int s = socket(PF_ROUTE, SOCK_RAW, AF_INET);
  if (s < 0) return -1;
  struct { struct rt_msghdr h; struct sockaddr_in dst, gw; } m;
  memset(&m, 0, sizeof m);
  m.h.rtm_msglen = sizeof m;
  m.h.rtm_version = RTM_VERSION;
  m.h.rtm_type = type;
  m.h.rtm_flags = RTF_UP | RTF_HOST | (allow ? RTF_GATEWAY : RTF_REJECT) | RTF_STATIC;
  m.h.rtm_addrs = RTA_DST | RTA_GATEWAY;
  m.h.rtm_pid = getpid();
  m.h.rtm_seq = 2;
  m.dst.sin_len = m.gw.sin_len = sizeof(struct sockaddr_in);
  m.dst.sin_family = m.gw.sin_family = AF_INET;
  m.dst.sin_addr = ip;
  if (allow) m.gw.sin_addr = g_gw; else m.gw.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  ssize_t rc = write(s, &m, sizeof m);
  int err = errno;
  close(s);
  return (rc == (ssize_t)sizeof m || (type == RTM_ADD && err == EEXIST) || (type == RTM_DELETE && err == ESRCH)) ? 0 : -(err ? err : 1);
}

static const char *const g_update_hosts[] = {
  /* PS5-Update-Blocklist (Firmware-Updates); bewusst keine Wildcards auf playstation.net/.com */
  "update.playstation.net",
  "update.net.playstation.net",
  "oss.dl.playstation.net",
  "dau01.ps5.update.playstation.net",
  "dbr01.ps5.update.playstation.net",
  "dcn01.ps5.update.playstation.net",
  "deu01.ps5.update.playstation.net",
  "dhk01.ps5.update.playstation.net",
  "djp01.ps5.update.playstation.net",
  "dkr01.ps5.update.playstation.net",
  "dmx01.ps5.update.playstation.net",
  "dru01.ps5.update.playstation.net",
  "dsa01.ps5.update.playstation.net",
  "dtw01.ps5.update.playstation.net",
  "duk01.ps5.update.playstation.net",
  "dus01.ps5.update.playstation.net",
  "fau01.ps5.update.playstation.net",
  "fbr01.ps5.update.playstation.net",
  "fcn01.ps5.update.playstation.net",
  "feu01.ps5.update.playstation.net",
  "fhk01.ps5.update.playstation.net",
  "fjp01.ps5.update.playstation.net",
  "fkr01.ps5.update.playstation.net",
  "fmx01.ps5.update.playstation.net",
  "fru01.ps5.update.playstation.net",
  "fsa01.ps5.update.playstation.net",
  "ftw01.ps5.update.playstation.net",
  "fuk01.ps5.update.playstation.net",
  "fus01.ps5.update.playstation.net",
  "hau01.ps5.update.playstation.net",
  "hbr01.ps5.update.playstation.net",
  "hcn01.ps5.update.playstation.net",
  "heu01.ps5.update.playstation.net",
  "hhk01.ps5.update.playstation.net",
  "hjp01.ps5.update.playstation.net",
  "hkr01.ps5.update.playstation.net",
  "hmx01.ps5.update.playstation.net",
  "hru01.ps5.update.playstation.net",
  "hsa01.ps5.update.playstation.net",
  "htw01.ps5.update.playstation.net",
  "huk01.ps5.update.playstation.net",
  "hus01.ps5.update.playstation.net",
  "gs2.ww.prod.dl.playstation.net",
  "gs2.ww.prod.dl.playstation.net.edgesuite.net",
  "gst.prod.dl.playstation.net",
  "gst.prod.dl.playstation.net.edgesuite.net",
  "sgst.prod.dl.playstation.net",
  "sgst.prod.dl.playstation.net.edgesuite.net",
  "gs.ww.np.dl.playstation.net",
  "gs.ww.np.dl.playstation.net.edgesuite.net",
  "b0.ww.np.dl.playstation.net",
  "b0.ww.np.dl.playstation.net.edgesuite.net",
  "a01.cdn.update.playstation.org.edgesuite.net",
  "al02.cdn.update.playstation.net",
  "psn-rsc.prod.dl.playstation.net",
  "apollo.dl.playstation.net",
  "apollo2.dl.playstation.net",
  "fswitch.dl.playstation.net",
  "crepo.ww.dl.playstation.net",
  NULL
};
static const char *const g_grp_api[]  = { "g-306.modapi.io", "api.mod.io", "mod.io", NULL };
static const char *const g_grp_cdn[]  = { "image.modcdn.io", "thumb.modcdn.io", "binary.modcdn.io", "assets.modcdn.io", NULL };
/* Upstream-DNS fuer den lokalen DNS-Dienst der PS5 (127.0.0.1): ohne Standard-Route erreicht er sonst keinen Resolver */
static const char *const g_grp_dns[]  = { "1.1.1.1", "1.0.0.1", "8.8.8.8", "8.8.4.4", "9.9.9.9", "149.112.112.112", "94.140.14.14", "94.140.15.15", "208.67.222.222", "208.67.220.220", NULL };

/* Test-Schalter fuer den Mod-Browser-Modus (Datei mmflags, Buchstaben): c = Cloudflare-Bereiche, d = oeffentliche DNS-Server,
 * a = mod.io-API-Hosts, i = Bild-/Download-Server. Standard: d + i (getestet: Bilder sichtbar, Mod-Browser bleibt offen). */
static int mm_has(char f) {
  char p[400], v[16];
  snprintf(p, sizeof p, "%s/mmflags", g_base);
  read_line(p, v, sizeof v, "di");
  return strchr(v, f) != NULL;
}
static const char *const *allow_list(void) {
  static const char *sel[32];
  int n = 0;
  if (mm_has('a')) for (int i = 0; g_grp_api[i]; i++) sel[n++] = g_grp_api[i];
  if (mm_has('i')) for (int i = 0; g_grp_cdn[i]; i++) sel[n++] = g_grp_cdn[i];
  if (mm_has('d')) for (int i = 0; g_grp_dns[i]; i++) sel[n++] = g_grp_dns[i];
  sel[n] = NULL;
  return sel;
}

/* Netz-Route (CIDR) ueber das Gateway. mod.io liegt hinter Cloudflare, dessen Anycast-Adressen je Anfrage wechseln;
 * einzelne aufgeloeste IPs reichen daher nicht - das Spiel bekommt vom DNS teils andere als wir. */
static int cidr_route(int type, const char *net, int bits) {
  struct in_addr ip, mk;
  if (inet_pton(AF_INET, net, &ip) != 1) return -1;
  mk.s_addr = htonl(bits ? 0xFFFFFFFFu << (32 - bits) : 0);
  int s = socket(PF_ROUTE, SOCK_RAW, AF_INET);
  if (s < 0) return -1;
  struct { struct rt_msghdr h; struct sockaddr_in dst, gw, mask; } m;
  memset(&m, 0, sizeof m);
  m.h.rtm_msglen = sizeof m;
  m.h.rtm_version = RTM_VERSION;
  m.h.rtm_type = type;
  m.h.rtm_flags = RTF_UP | RTF_GATEWAY | RTF_STATIC;
  m.h.rtm_addrs = RTA_DST | RTA_GATEWAY | RTA_NETMASK;
  m.h.rtm_pid = getpid();
  m.h.rtm_seq = 3;
  m.dst.sin_len = m.gw.sin_len = m.mask.sin_len = sizeof(struct sockaddr_in);
  m.dst.sin_family = m.gw.sin_family = m.mask.sin_family = AF_INET;
  m.dst.sin_addr = ip;
  m.gw.sin_addr = g_gw;
  m.mask.sin_addr = mk;
  ssize_t rc = write(s, &m, sizeof m);
  int err = errno;
  close(s);
  return (rc == (ssize_t)sizeof m || (type == RTM_ADD && err == EEXIST) || (type == RTM_DELETE && err == ESRCH)) ? 0 : -(err ? err : 1);
}
static const struct { const char *net; int bits; } g_cf[] = {   /* oeffentliche Cloudflare-IPv4-Bereiche */
  { "173.245.48.0", 20 }, { "103.21.244.0", 22 }, { "103.22.200.0", 22 }, { "103.31.4.0", 22 }, { "141.101.64.0", 18 },
  { "108.162.192.0", 18 }, { "190.93.240.0", 20 }, { "188.114.96.0", 20 }, { "197.234.240.0", 22 }, { "198.41.128.0", 17 },
  { "162.158.0.0", 15 }, { "104.16.0.0", 13 }, { "104.24.0.0", 14 }, { "172.64.0.0", 13 }, { "131.0.72.0", 22 }
};
static int g_cf_on;
static void cf_allow(int on) {
  int ok = 0, n = (int)(sizeof g_cf / sizeof g_cf[0]);
  for (int i = 0; i < n; i++) if (!cidr_route(on ? RTM_ADD : RTM_DELETE, g_cf[i].net, g_cf[i].bits)) ok++;
  g_cf_on = on;
  ev("Cloudflare-Bereiche (mod.io) %s: %d/%d", on ? "erlaubt" : "entfernt", ok, n);
}

/* Hostliste: blockhosts.txt (je Zeile ein Name), sonst Standard */
static int load_blockhosts(const char *const *builtin, int extras, char hosts[][96], int max) {
  char p[400];
  int n = 0;
  for (int i = 0; builtin[i] && n < max; i++) snprintf(hosts[n++], 96, "%s", builtin[i]);
  snprintf(p, sizeof p, "%s/blockhosts.txt", g_base);   /* zusaetzliche Hosts; Filterlisten-Schreibweise ||host^ ist erlaubt */
  FILE *f = extras ? fopen(p, "r") : NULL;
  if (f) {
    char line[160];
    while (n < max && fgets(line, sizeof line, f)) {
      char *a = line;
      while (*a == ' ' || *a == '\t' || *a == '|') a++;
      size_t l = strlen(a);
      while (l && (a[l - 1] == '\n' || a[l - 1] == '\r' || a[l - 1] == ' ' || a[l - 1] == '^')) a[--l] = 0;
      if (!l || a[0] == '#' || l >= 96) continue;
      snprintf(hosts[n++], 96, "%s", a);
    }
    fclose(f);
  }
  return n;
}

/* Hosts neu aufloesen und neue IPs sperren (CDN-Adressen wechseln). Rueckgabe: Anzahl neu gesperrter IPs. */
static int bogus_ip(struct in_addr ip) {   /* 0.0.0.0 (DNS-Filter), Loopback, Link-Local, private Netze: nie als Ziel behandeln */
  uint32_t a = ntohl(ip.s_addr);
  return a == 0 || (a >> 24) == 127 || (a >> 16) == 0xA9FE || (a >> 24) == 10 || (a >> 20) == 0xAC1 || (a >> 16) == 0xC0A8 || a == 0xFFFFFFFFu;
}
static int block_refresh(blockset_t *bs, const char *const *builtin, int extras, int allow) {
  static char hosts[128][96];
  int nh = load_blockhosts(builtin, extras, hosts, 128), added = 0;
  for (int h = 0; h < nh; h++) {
    struct addrinfo hints, *res = NULL, *a;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(hosts[h], NULL, &hints, &res) || !res) { ev("%s: %s nicht aufloesbar", allow ? "Erlaubt" : "Sperre", hosts[h]); continue; }
    for (a = res; a; a = a->ai_next) {
      struct in_addr ip = ((struct sockaddr_in *)a->ai_addr)->sin_addr;
      if (bogus_ip(ip)) continue;
      int k;
      for (k = 0; k < bs->n; k++) if (bs->ip[k].s_addr == ip.s_addr) break;
      if (k < bs->n || bs->n >= MAX_BLOCK) continue;
      int rc = host_route(RTM_ADD, ip, allow);
      char ips[24];
      inet_ntop(AF_INET, &ip, ips, sizeof ips);
      ev("%s %s (%s): %s", allow ? "Erlaubt" : "Sperre", hosts[h], ips, rc ? "FEHLER" : "ok");
      if (!rc) { bs->ip[bs->n++] = ip; added++; }
    }
    freeaddrinfo(res);
  }
  return added;
}

/* Update-Schutz: dauerhaft, unabhaengig vom Spiel und vom Kill-Switch */
static int g_upd_on;
static void upd_on(void) {
  int n = block_refresh(&g_upd_set, g_update_hosts, 0, 0);
  if (!g_upd_on) { ev("Update-Schutz aktiv: %d IPs gesperrt", g_upd_set.n); notify("Update-Schutz aktiv: %d IPs der PS5-Update-Server gesperrt", g_upd_set.n); }
  else if (n) ev("Update-Schutz: %d neue IPs", n);
  g_upd_on = 1;
}

/* Ohne Standard-Route erreicht das Spiel einen DNS-Server ausserhalb des Heimnetzes nicht mehr
 * und kann dann auch erlaubte Hosts nicht aufloesen. Darum die Nameserver aus /etc/resolv.conf
 * ebenfalls per Host-Route ueber das Gateway erlauben (Adressen im Heimnetz sind ohnehin erreichbar). */
static int allow_dns(blockset_t *bs) {
  int added = 0, seen = 0;
  /* Nameserver der PS5 (NetCtl: 16 = Standard-Gateway, 17 = erster, 18 = zweiter DNS), danach resolv.conf */
  char names[8][64]; int nn = 0;
  static union { char buf[512]; long long align; } info;
  sceNetCtlInit();
  for (int code = 16; code <= 18; code++) {
    memset(&info, 0, sizeof info);
    int rc = sceNetCtlGetInfo(code, &info);
    ev("NetCtl %s: %s (rc %d)", code == 16 ? "Gateway" : code == 17 ? "DNS 1" : "DNS 2", rc ? "-" : info.buf, rc);
    if (!rc && code >= 17 && info.buf[0] && nn < 8) snprintf(names[nn++], 64, "%s", info.buf);
  }
  FILE *f = fopen("/etc/resolv.conf", "r");
  char line[200];
  while (f && fgets(line, sizeof line, f) && nn < 8) {
    char ipb[64];
    if (sscanf(line, "nameserver %63s", ipb) == 1) snprintf(names[nn++], 64, "%s", ipb);
  }
  if (f) fclose(f);
  for (int i = 0; i < nn; i++) {
    char *ipb = names[i];
    struct in_addr ip;
    if (inet_pton(AF_INET, ipb, &ip) != 1) continue;
    seen++;
    if (bogus_ip(ip) || bs->n >= MAX_BLOCK) { ev("DNS %s: lokal/Heimnetz, keine Route moeglich oder noetig", ipb); continue; }
    int rc = host_route(RTM_ADD, ip, 1);
    ev("Erlaubt DNS %s: %s", ipb, rc ? "FEHLER" : "ok");
    if (!rc) { bs->ip[bs->n++] = ip; added++; }
  }
  if (!seen) ev("DNS: keine Nameserver gefunden");
  return added;
}

/* Kurzbeschreibung des Netzwerkzustands: "eth0=10.0.0.5 gw=10.0.0.1" */
static void net_snapshot(char *out, size_t n) {
  struct ifaddrs *ifa, *i;
  size_t k = 0;
  out[0] = 0;
  if (!getifaddrs(&ifa)) {
    for (i = ifa; i; i = i->ifa_next) {
      if (!i->ifa_name || (i->ifa_flags & IFF_LOOPBACK) || !(i->ifa_flags & IFF_UP)) continue;
      if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET) continue;
      char ip[24];
      inet_ntop(AF_INET, &((struct sockaddr_in *)i->ifa_addr)->sin_addr, ip, sizeof ip);
      k += (size_t)snprintf(out + k, n - k, "%s%s=%s", k ? " " : "", i->ifa_name, ip);
      if (k >= n) { k = n - 1; break; }
    }
    freeifaddrs(ifa);
  }
  if (!k) snprintf(out, n, "keine IP");
  struct in_addr g;
  size_t l = strlen(out);
  if (l + 24 < n) {
    if (!find_default_gw(&g)) { char ip[24]; inet_ntop(AF_INET, &g, ip, sizeof ip); snprintf(out + l, n - l, " gw=%s", ip); }
    else snprintf(out + l, n - l, " KEIN gw");
  }
}

static void net_down(int mode) {
  struct ifaddrs *ifa, *i;
  if (g_mode) return;                      /* schon abgeschaltet */
  if (mode == 3) {                         /* Internet aus (Standard-Route weg), aber mod.io per Host-Route erlaubt */
    g_has_gw = !find_default_gw(&g_gw);
    if (!g_has_gw) { notify("Kill-Switch: keine Standard-Route gefunden"); return; }
    g_game_set.n = 0;
    { char fl[16]; snprintf(fl, sizeof fl, "%s%s%s%s", mm_has('c') ? "c" : "", mm_has('d') ? "d" : "", mm_has('a') ? "a" : "", mm_has('i') ? "i" : ""); ev("Test-Schalter: %s", fl[0] ? fl : "(keine)"); }
    if (mm_has('c')) cf_allow(1);
    if (mm_has('d')) allow_dns(&g_game_set);
    block_refresh(&g_game_set, allow_list(), 1, 1);
    int rc = route_del_default(g_gw);
    if (rc) { notify("Kill-Switch: Route liess sich nicht entfernen (Fehler %d)", -rc); g_has_gw = 0; return; }
    g_mode = 3;
    notify("Kill-Switch aktiv: kein Internet, nur mod.io erreichbar (%d IPs)", g_game_set.n);
    return;
  }
  if (mode == 2) {                         /* Route-Modus: Schnittstellen bleiben an, nur die Standard-Route faellt weg */
    g_has_gw = !find_default_gw(&g_gw);
    if (!g_has_gw) { notify("Kill-Switch (Route): keine Standard-Route gefunden"); return; }
    int rc = route_del_default(g_gw);
    if (rc) { notify("Kill-Switch (Route): Route liess sich nicht entfernen (Fehler %d)", -rc); g_has_gw = 0; return; }
    g_mode = 2;
    notify("Kill-Switch aktiv (Route): kein Internet, das Heimnetz bleibt erreichbar");
    return;
  }
  if (g_ndown || getifaddrs(&ifa)) return;
  g_has_gw = !find_default_gw(&g_gw);
  /* erst merken (Name + IPv4-Adresse + Gateway), dann abschalten */
  for (i = ifa; i; i = i->ifa_next) {
    if (!i->ifa_name || (i->ifa_flags & IFF_LOOPBACK) || !(i->ifa_flags & IFF_UP)) continue;
    int k;
    for (k = 0; k < g_ndown; k++) if (!strcmp(g_down[k].name, i->ifa_name)) break;
    if (k == g_ndown) {
      if (g_ndown >= 8) continue;
      memset(&g_down[k], 0, sizeof g_down[k]);
      snprintf(g_down[k].name, IFNAMSIZ, "%s", i->ifa_name);
      g_ndown++;
    }
    if (i->ifa_addr && i->ifa_addr->sa_family == AF_INET && !g_down[k].has_addr) {
      memcpy(&g_down[k].addr, i->ifa_addr, sizeof(struct sockaddr_in));
      if (i->ifa_netmask) memcpy(&g_down[k].mask, i->ifa_netmask, sizeof(struct sockaddr_in));
      g_down[k].has_addr = 1;
    }
  }
  freeifaddrs(ifa);
  int ok = 0;
  for (int k = 0; k < g_ndown; k++) if (!if_set(g_down[k].name, 0)) ok++;
  notify(ok ? "Kill-Switch aktiv: Netzwerk aus" : "Kill-Switch: Netzwerk liess sich nicht abschalten");
  if (!ok) g_ndown = 0; else g_mode = 1;
}
static void net_up(void) {
  if (g_mode == 3) {                       /* mod.io-Ausnahmen wieder entfernen */
    int fail = 0;
    for (int k = 0; k < g_game_set.n; k++) if (host_route(RTM_DELETE, g_game_set.ip[k], 1)) fail++;
    if (g_cf_on) cf_allow(0);
    ev("mod.io-Ausnahmen entfernt: %d Routen%s", g_game_set.n, fail ? ", mit Fehlern" : "");
    g_game_set.n = 0; g_mode = 2;          /* weiter wie Route-Modus: Standard-Route wieder eintragen */
  }
  if (g_mode == 2) {                       /* nur die Route wieder eintragen */
    int rc = -1;
    for (int t = 0; t < 10 && rc; t++) { rc = route_add_default(g_gw); if (rc) sleep(1); }
    struct in_addr chk;
    int have = !find_default_gw(&chk);
    ev("Route wiederherstellen: %s (Eintrag %s)", rc ? "FEHLER" : "ok", have ? "vorhanden" : "FEHLT");
    notify(rc ? "Internet wieder an: Route liess sich nicht wiederherstellen (Fehler %d)" : "Internet wieder an (Route wiederhergestellt)", -rc);
    g_mode = 0; g_has_gw = 0;
    return;
  }
  if (!g_ndown) return;
  for (int k = 0; k < g_ndown; k++) if_set(g_down[k].name, 1);
  sleep(4);
  int restored = 0, missing = 0;
  for (int k = 0; k < g_ndown; k++) {
    if (!g_down[k].has_addr || if_has_addr(g_down[k].name)) continue;
    struct ifreq ifr;
    memset(&ifr, 0, sizeof ifr);
    strncpy(ifr.ifr_name, g_down[k].name, IFNAMSIZ - 1);
    memcpy(&ifr.ifr_addr, &g_down[k].addr, sizeof(struct sockaddr_in));
    int rc = if_ioctl(SIOCSIFADDR, &ifr);
    int er = errno;
    memcpy(&ifr.ifr_addr, &g_down[k].mask, sizeof(struct sockaddr_in));
    if (!rc) if_ioctl(SIOCSIFNETMASK, &ifr);
    if (!rc && if_has_addr(g_down[k].name)) restored++;
    else { missing++; ev("IP auf %s setzen: %s (errno %d)", g_down[k].name, rc ? "FEHLER" : "gesetzt, aber nicht sichtbar", rc ? er : 0); }
  }
  g_ndown = 0;
  int gw_ok = 0;
  if (g_has_gw && !missing) {
    for (int t = 0; t < 6 && !gw_ok; t++) {
      if (!route_add_default(g_gw)) gw_ok = 1; else sleep(1);
    }
  }
  if (missing) notify("Netzwerk an, aber ohne IP-Adresse. Bitte in den PS5-Netzwerkeinstellungen neu verbinden.");
  else if (g_has_gw && !gw_ok) notify("Netzwerk an, aber das Gateway liess sich nicht wiederherstellen. Bitte in den PS5-Netzwerkeinstellungen neu verbinden.");
  else if (gw_ok) notify("Netzwerk wieder an (IP-Adresse und Gateway wiederhergestellt)");
  else notify("Netzwerk wieder an");
  g_has_gw = 0;
  g_mode = 0;
}
#else
static void net_snapshot(char *out, size_t n) { snprintf(out, n, "(nur PS5)"); }
static void net_down(int mode) { (void)mode; notify("(Kill-Switch nur auf der PS5)"); }
static void net_up(void) {}
static int g_mode;
static int g_upd_on;
typedef struct { int n; } blockset_t;
static blockset_t g_game_set;
static const char *const *allow_list(void) { static const char *e[1] = { 0 }; return e; }
static int block_refresh(blockset_t *bs, const char *const *b, int e, int a) { (void)bs; (void)b; (void)e; (void)a; return 0; }
static void upd_on(void) { g_upd_on = 1; notify("(Update-Schutz nur auf der PS5)"); }
#endif

/* Mod-Browser-Modus: standardmaessig immer an = "Internet aus, mod.io erlaubt" (Modus 3), solange das Spiel laeuft.
 * Abschalten nur ueber die Datei "nokillswitch" (Knopf in der Oberflaeche). Alte killswitch-Dateien werden ignoriert. */
static int ks_mode(void) {
  char p[400];
  snprintf(p, sizeof p, "%s/nokillswitch", g_base);
  return is_file(p) ? 0 : 3;
}
static const char *ks_name(int m) { return m == 3 ? "Internet aus, mod.io erlaubt" : m == 2 ? "Route" : m == 1 ? "Schnittstellen" : "aus"; }

/* ------------------------------------------------------------ Import aus ZIP */
static int import_zip(const char *zippath, const char *id, char *msg, size_t mn) {
  zip_t z; zent_t e;
  if (zip_open(&z, zippath)) { snprintf(msg, mn, "ZIP nicht lesbar (oder ZIP64)"); return -1; }
  int has_ps5 = 0, n = 0, rc = 0;
  while (zip_next(&z, &e)) if (ends_with(e.name, ".pak") && is_ps5_pak(base_name(e.name))) has_ps5 = 1;
  zip_rewind(&z);
  char dir[512];
  snprintf(dir, sizeof dir, "%s/%s", g_src0, id);
  if (mkdirs(dir)) { zip_close(&z); snprintf(msg, mn, "Ordner nicht anlegbar"); return -1; }
  while (!rc && zip_next(&z, &e)) {
    const char *b = base_name(e.name);
    if (!ends_with(b, ".pak") || skip_pak(b) || strlen(b) > 96 || b[0] == '.') continue;
    if (has_ps5 && !strcasecmp(b, "playstation_4.pak")) continue;
    char part[768], fin[768];
    snprintf(fin, sizeof fin, "%s/%s", dir, b);
    snprintf(part, sizeof part, "%s.part", fin);
    FILE *out = fopen(part, "wb");
    if (!out) { rc = -1; break; }
    rc = zip_extract(&z, &e, out, NULL, 0, NULL);
    if (fclose(out)) rc = -1;
    if (!rc) rc = rename(part, fin); else unlink(part);
    if (!rc) n++;
  }
  zip_close(&z);
  if (rc) { snprintf(msg, mn, "Fehler beim Entpacken (Speicher voll oder ZIP defekt)"); return -1; }
  if (!n) { snprintf(msg, mn, "Keine passenden .pak-Dateien im ZIP"); return -1; }
  snprintf(msg, mn, "%d Datei(en) importiert%s", n, has_ps5 ? "" : " - Achtung: keine PS5-Texturen");
  return 0;
}

/* ------------------------------------------------------------ Weboberfläche */
typedef struct { char *p; size_t n, cap; } sb_t;

static void sb_addf(sb_t *b, const char *fmt, ...) {
  va_list ap;
  for (;;) {
    va_start(ap, fmt);
    int k = vsnprintf(b->p + b->n, b->cap - b->n, fmt, ap);
    va_end(ap);
    if (k >= 0 && (size_t)k < b->cap - b->n) { b->n += k; return; }
    b->cap = b->cap * 2 + (k > 0 ? k : 0) + 256;
    b->p = realloc(b->p, b->cap);
    if (!b->p) exit(1);
  }
}
static void sb_json(sb_t *b, const char *s) {
  sb_addf(b, "\"");
  for (; *s; s++) {
    unsigned char c = (unsigned char)*s;
    if (c == '"' || c == '\\') sb_addf(b, "\\%c", c);
    else if (c >= 32) sb_addf(b, "%c", c);
  }
  sb_addf(b, "\"");
}
static void send_all(int fd, const void *buf, size_t len) {
  const char *p = buf;
  while (len) {
    ssize_t w = write(fd, p, len);
    if (w <= 0) return;
    p += w; len -= w;
  }
}
static void reply(int fd, int code, const char *type, const void *body, size_t len) {
  char h[256];
  int n = snprintf(h, sizeof h,
                   "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
                   "Cache-Control: no-store\r\nConnection: close\r\n\r\n",
                   code, code == 200 ? "OK" : "Error", type, len);
  send_all(fd, h, n);
  send_all(fd, body, len);
}
static void reply_text(int fd, int code, const char *msg) {
  reply(fd, code, "text/plain; charset=utf-8", msg, strlen(msg));
}

static int qget(const char *q, const char *key, char *out, size_t n) {
  size_t kl = strlen(key);
  out[0] = 0;
  while (q && *q) {
    if (!strncmp(q, key, kl) && q[kl] == '=') {
      q += kl + 1;
      size_t j = 0;
      while (*q && *q != '&' && j + 1 < n) {
        if (*q == '%' && isxdigit((unsigned char)q[1]) && isxdigit((unsigned char)q[2])) {
          char hx[3] = { q[1], q[2], 0 };
          out[j++] = (char)strtol(hx, NULL, 16);
          q += 3;
        } else if (*q == '+') { out[j++] = ' '; q++; }
        else out[j++] = *q++;
      }
      out[j] = 0;
      return 1;
    }
    q = strchr(q, '&');
    if (q) q++;
  }
  return 0;
}

static int valid_pak(const char *s) {
  size_t n = strlen(s);
  if (n < 5 || n > 96 || s[0] == '.' || !ends_with(s, ".pak")) return 0;
  for (; *s; s++)
    if (!isalnum((unsigned char)*s) && *s != '.' && *s != '_' && *s != '-') return 0;
  return 1;
}

static void clean_name(const char *in, char *out, size_t n) {
  size_t j = 0;
  for (; *in && j + 1 < n; in++) {
    unsigned char c = (unsigned char)*in;
    if (c >= 32 && c < 127 && c != '"' && c != '\\') out[j++] = (char)c;
  }
  while (j && out[j - 1] == ' ') j--;
  out[j] = 0;
}

static char g_inst[MAX_MODS * 14 + 8];   /* IDs, die beim letzten Spielstart eingespielt wurden: "|123|456" */
static int was_installed(const char *id) {
  char key[20];
  snprintf(key, sizeof key, "|%s", id);
  size_t n = strlen(key);
  for (const char *q = g_inst; (q = strstr(q, key)); q++)
    if (q[n] == 0 || q[n] == '|') return 1;
  return 0;
}

static void state_mod(sb_t *b, const char *id, const char *dir, int source, int *first) {
  char name[100], price[32], dflt[40], p[1024];
  snprintf(dflt, sizeof dflt, "Mod %s", id);
  snprintf(p, sizeof p, "%s/name.txt", dir);
  read_line(p, name, sizeof name, dflt);
  read_price(dir, price, sizeof price);
  long long total = 0;
  int ps5 = 0, nf = 0;
  sb_t f = { 0 };
  sb_addf(&f, "[");
  DIR *d = opendir(dir);
  if (d) {
    struct dirent *e;
    while ((e = readdir(d))) {
      if (!ends_with(e->d_name, ".pak")) continue;
      snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
      total += fsize(p) > 0 ? fsize(p) : 0;
      if (is_ps5_pak(e->d_name)) ps5 = 1;
      if (nf++) sb_addf(&f, ",");
      sb_json(&f, e->d_name);
    }
    closedir(d);
  }
  sb_addf(&f, "]");
  snprintf(p, sizeof p, "%s/logo.txt", dir);
  int has_logo = is_file(p);
  snprintf(p, sizeof p, "%s/Mods/.modio/mods/%s", g_download0, id);
  sb_addf(b, "%s{\"id\":\"%s\",\"name\":", *first ? "" : ",", id);
  sb_json(b, source ? name : "(nur im Spiel)");
  sb_addf(b, ",\"size\":%lld,\"ps5\":%s,\"installed\":%s,\"source\":%s,\"logo\":%s,\"price\":\"%s\",\"files\":%s}",
          total, ps5 ? "true" : "false", (is_dir(p) || was_installed(id)) ? "true" : "false",
          source ? "true" : "false", has_logo ? "true" : "false", price, f.p);
  free(f.p);
  *first = 0;
}

static void api_state(int fd) {
  static char seen[MAX_MODS][16];
  int nseen = 0, first = 1;
  char p[1024];
  sb_t b = { 0 };
  int ks = ks_mode();
  char mmf[16]; { char mp[400]; snprintf(mp, sizeof mp, "%s/mmflags", g_base); read_line(mp, mmf, sizeof mmf, "di"); if (!strcmp(mmf, "-")) mmf[0] = 0; }
  snprintf(p, sizeof p, "%s/mirror", g_base);
  int mi = is_file(p);
  snprintf(p, sizeof p, "%s/installed.txt", g_base);
  g_inst[0] = 0;
  FILE *ff = fopen(p, "rb");
  if (ff) { size_t kn = fread(g_inst, 1, sizeof g_inst - 1, ff); g_inst[kn] = 0; fclose(ff); }
  snprintf(p, sizeof p, "%s/last-sync.txt", g_base);
  struct stat rs;
  long long synced = stat(p, &rs) == 0 ? (long long)rs.st_mtime : 0;
  sb_addf(&b, "{\"version\":\"" VERSION "\",\"running\":%s,\"killswitch\":%d,\"mmflags\":\"%s\",\"updateblock\":%s,\"mirror\":%s,\"sync\":%lld,\"mods\":[",
          is_dir(g_download0) ? "true" : "false", ks, mmf, g_upd_on ? "true" : "false", mi ? "true" : "false", synced);
  for (int si = 0; si <= 3; si++) {
    char root[700];
    if (si < 3) snprintf(root, sizeof root, "%s", g_sources[si]);
    else snprintf(root, sizeof root, "%s/Mods/.modio/mods", g_download0);
    DIR *d = opendir(root);
    if (!d) continue;
    struct dirent *e;
    while ((e = readdir(d))) {
      if (!valid_id(e->d_name) || in_list(seen, nseen, e->d_name) || nseen >= MAX_MODS) continue;
      snprintf(p, sizeof p, "%s/%s", root, e->d_name);
      if (!is_dir(p)) continue;
      snprintf(seen[nseen++], 16, "%s", e->d_name);
      state_mod(&b, e->d_name, p, si < 3, &first);
    }
    closedir(d);
  }
  sb_addf(&b, "],\"inbox\":[");
  first = 1;
  for (int i = 0; i < 5; i++) {
    DIR *d = opendir(g_inbox[i]);
    if (!d) continue;
    struct dirent *e;
    while ((e = readdir(d))) {
      if (!ends_with(e->d_name, ".zip") || e->d_name[0] == '.') continue;
      snprintf(p, sizeof p, "%s/%s", g_inbox[i], e->d_name);
      if (!is_file(p)) continue;
      sb_addf(&b, "%s{\"path\":", first ? "" : ",");
      sb_json(&b, p);
      sb_addf(&b, ",\"name\":");
      sb_json(&b, e->d_name);
      sb_addf(&b, ",\"size\":%lld}", fsize(p));
      first = 0;
    }
    closedir(d);
  }
  sb_addf(&b, "]}");
  reply(fd, 200, "application/json", b.p, b.n);
  free(b.p);
}

static void api_upload(int fd, const char *q, const char *body, size_t have, long long clen) {
  char id[32], file[128], offs[32], done[8], dir[512], part[768], fin[768];
  qget(q, "id", id, sizeof id);
  qget(q, "file", file, sizeof file);
  qget(q, "off", offs, sizeof offs);
  qget(q, "done", done, sizeof done);
  if (!valid_id(id) || !valid_pak(file)) { reply_text(fd, 400, "Ungueltige ID oder Dateiname"); return; }
  long long off = atoll(offs);
  snprintf(dir, sizeof dir, "%s/%s", g_src0, id);
  snprintf(fin, sizeof fin, "%s/%s", dir, file);
  snprintf(part, sizeof part, "%s.part", fin);
  if (mkdirs(dir)) { reply_text(fd, 500, "Ordner nicht anlegbar"); return; }
  if (off && fsize(part) != off) { reply_text(fd, 409, "Upload unterbrochen - bitte neu starten"); return; }
  int out = open(part, O_WRONLY | O_CREAT | (off ? O_APPEND : O_TRUNC), 0777);
  if (out < 0) { reply_text(fd, 500, "Datei nicht schreibbar"); return; }
  static char buf[1 << 18];
  long long left = clen;
  int ok = 1;
  if (have) { if (write(out, body, have) != (ssize_t)have) ok = 0; left -= have; }
  while (ok && left > 0) {
    ssize_t n = read(fd, buf, left < (long long)sizeof buf ? (size_t)left : sizeof buf);
    if (n <= 0) { ok = 0; break; }
    if (write(out, buf, n) != n) ok = 0;
    left -= n;
  }
  if (close(out)) ok = 0;
  if (!ok) { unlink(part); reply_text(fd, 500, "Schreibfehler (Speicher voll?)"); return; }
  if (done[0] == '1' && rename(part, fin)) { reply_text(fd, 500, "Umbenennen fehlgeschlagen"); return; }
  reply_text(fd, 200, "ok");
}

static void touch_or_rm(const char *name, int create) {
  char p[512];
  snprintf(p, sizeof p, "%s/%s", g_base, name);
  if (create) write_text(p, ""); else unlink(p);
}

static int inbox_path_ok(const char *path) {
  if (strstr(path, "..") || !ends_with(path, ".zip")) return 0;
  for (int i = 0; i < 5; i++) {
    size_t n = strlen(g_inbox[i]);
    if (!strncmp(path, g_inbox[i], n) && path[n] == '/' && !strchr(path + n + 1, '/')) return 1;
  }
  return 0;
}

static void handle(int fd) {
  static char req[16384];
  size_t n = 0;
  char *end = NULL;
  while (n < sizeof req - 1) {
    ssize_t r = read(fd, req + n, sizeof req - 1 - n);
    if (r <= 0) return;
    n += r;
    req[n] = 0;
    if ((end = strstr(req, "\r\n\r\n"))) break;
  }
  if (!end) return;
  char *body = end + 4;
  size_t have = n - (body - req);
  *end = 0;
  char method[8] = "", path[2048] = "";
  sscanf(req, "%7s %2047s", method, path);
  long long clen = 0;
  for (char *l = req; (l = strstr(l, "\r\n")); ) {
    l += 2;
    if (!strncasecmp(l, "Content-Length:", 15)) clen = atoll(l + 15);
  }
  char *q = strchr(path, '?');
  if (q) *q++ = 0;
  int post = !strcmp(method, "POST");
  char id[32], v[16], v2[300], p[1024], msg[256];

  if (!strcmp(path, "/") && !post) { reply(fd, 200, "text/html; charset=utf-8", ui_html, ui_html_len); return; }
  if (!strcmp(path, "/api/state")) { pthread_mutex_lock(&g_lock); api_state(fd); pthread_mutex_unlock(&g_lock); return; }
  if (!strcmp(path, "/api/events") && !post) {
    char ep[400];
    snprintf(ep, sizeof ep, "%s/events.log", g_base);
    FILE *ef = fopen(ep, "rb");
    if (!ef) { reply_text(fd, 200, "Noch keine Ereignisse."); return; }
    static char eb[16384];
    fseek(ef, 0, SEEK_END);
    long esz = ftell(ef);
    long eoff = esz > (long)sizeof eb - 1 ? esz - ((long)sizeof eb - 1) : 0;   /* nur das Ende */
    fseek(ef, eoff, SEEK_SET);
    size_t en = fread(eb, 1, sizeof eb - 1, ef);
    fclose(ef);
    reply(fd, 200, "text/plain; charset=utf-8", eb, en);
    return;
  }
  if (!strcmp(path, "/api/blockhosts") && !post) {   /* Hostliste fuer die gezielte Sperre */
    char hp[400], hb[512];
    snprintf(hp, sizeof hp, "%s/blockhosts.txt", g_base);
    FILE *hf = fopen(hp, "rb");
    size_t hn = hf ? fread(hb, 1, sizeof hb - 1, hf) : 0;
    if (hf) fclose(hf);
    
    reply(fd, 200, "text/plain; charset=utf-8", hb, hn);
    return;
  }
  if (!strcmp(path, "/api/diag") && !post) {
    char dp[400];
    snprintf(dp, sizeof dp, "%s/diag-tree.txt", g_base);
    FILE *df = fopen(dp, "rb");
    if (!df) { reply_text(fd, 200, "Noch keine Diagnose. Sie entsteht ca. 10 Sekunden nach dem Start von SnowRunner und wird alle 20 Sekunden aktualisiert."); return; }
    static char db[32768];
    size_t dn = fread(db, 1, sizeof db - 1, df);
    fclose(df);
    reply(fd, 200, "text/plain; charset=utf-8", db, dn);
    return;
  }
  if (!strcmp(path, "/api/report") && !post) {   /* nur lesen - darf per GET */
    char rp[400];
    snprintf(rp, sizeof rp, "%s/last-sync.txt", g_base);
    FILE *rf = fopen(rp, "rb");
    if (!rf) { reply_text(fd, 200, "Noch kein Abgleich. Das Protokoll entsteht beim naechsten Start von SnowRunner."); return; }
    static char rb[16384];
    size_t rn = fread(rb, 1, sizeof rb - 1, rf);
    fclose(rf);
    reply(fd, 200, "text/plain; charset=utf-8", rb, rn);
    return;
  }
  if (!post) { reply_text(fd, 404, "nicht gefunden"); return; }
  if (!strcmp(path, "/api/upload")) { api_upload(fd, q, body, have, clen); return; }

  pthread_mutex_lock(&g_lock);
  int running = is_dir(g_download0);
  if (!strcmp(path, "/api/import") && qget(q, "id", id, sizeof id) && valid_id(id)) {
    static char zp[1024]; char nm[128], clean[80];
    qget(q, "path", zp, sizeof zp);
    qget(q, "name", nm, sizeof nm);
    if (!inbox_path_ok(zp)) reply_text(fd, 400, "Ungueltiger Pfad");
    else if (import_zip(zp, id, msg, sizeof msg)) reply_text(fd, 500, msg);
    else {
      clean_name(nm, clean, sizeof clean);
      if (clean[0]) { snprintf(p, sizeof p, "%s/%s/name.txt", g_src0, id); write_text(p, clean); }
      reply_text(fd, 200, msg);
    }
  } else if (!strcmp(path, "/api/logo") && qget(q, "id", id, sizeof id) && valid_id(id)) {
    static const char *keys[5] = { "f", "o", "a", "b", "c" };
    char u[5][320], all[1700] = "";
    int okl = 1;
    for (int i = 0; i < 5; i++) {
      qget(q, keys[i], u[i], sizeof u[i]);
      size_t l = strlen(u[i]);
      if (!l || l > 300) okl = 0;
      for (size_t k = 0; k < l; k++) { unsigned char c = (unsigned char)u[i][k]; if (c < 33 || c > 126 || c == '"' || c == '\\') okl = 0; }
      if (okl) { strcat(all, u[i]); strcat(all, "\n"); }
    }
    snprintf(p, sizeof p, "%s/%s", g_src0, id);
    if (!okl) reply_text(fd, 400, "Ungueltige Logo-Adressen");
    else if (!is_dir(p)) reply_text(fd, 404, "Mod nicht in der Garage");
    else { snprintf(p, sizeof p, "%s/%s/logo.txt", g_src0, id); write_text(p, all); reply_text(fd, 200, "Logo gespeichert."); }
  } else if (!strcmp(path, "/api/name") && qget(q, "id", id, sizeof id) && valid_id(id)) {
    char nm[128], clean[80];
    qget(q, "name", nm, sizeof nm);
    clean_name(nm, clean, sizeof clean);
    snprintf(p, sizeof p, "%s/%s", g_src0, id);
    if (!is_dir(p) || !clean[0]) reply_text(fd, 404, "Mod nicht in der Garage");
    else { snprintf(p, sizeof p, "%s/%s/name.txt", g_src0, id); write_text(p, clean); reply_text(fd, 200, "Name gespeichert."); }
  } else if (!strcmp(path, "/api/price") && qget(q, "id", id, sizeof id) && valid_id(id)) {
    char mode[16], val[16], line[40] = "orig";
    qget(q, "mode", mode, sizeof mode);
    qget(q, "val", val, sizeof val);
    long x = atol(val);
    if (x < 0) x = 0;
    if (x > 99999999) x = 99999999;
    if (!strcmp(mode, "free")) snprintf(line, sizeof line, "free");
    else if (!strcmp(mode, "pct")) snprintf(line, sizeof line, "pct:%ld", x);
    else if (!strcmp(mode, "fix")) snprintf(line, sizeof line, "fix:%ld", x);
    snprintf(p, sizeof p, "%s/%s", g_src0, id);
    if (!is_dir(p)) reply_text(fd, 404, "Mod nicht in der Garage");
    else {
      snprintf(p, sizeof p, "%s/%s/price.txt", g_src0, id);
      write_text(p, line);
      if (running) { sync_all(g_download0, NULL, 0); reply_text(fd, 200, "Preis gespeichert und im Spiel aktualisiert (Spielstand neu laden)."); }
      else reply_text(fd, 200, "Preis gespeichert. Gilt ab dem naechsten Spielstart.");
    }
  } else if (!strcmp(path, "/api/delete") && qget(q, "id", id, sizeof id) && valid_id(id)) {
    for (int si = 0; si < 3; si++) {
      snprintf(p, sizeof p, "%s/%s", g_sources[si], id);
      if (is_dir(p)) rm_tree(p);
    }
    if (running) {
      snprintf(p, sizeof p, "%s/Mods/.modio/mods/%s", g_download0, id);
      if (is_dir(p)) rm_tree(p);
      sync_all(g_download0, NULL, 0);
    }
    reply_text(fd, 200, running ? "Geloescht (auch im Spiel)." :
               "Aus der Garage geloescht. Im Spiel wird er entfernt, wenn 'Spiegeln' an ist.");
  } else if (!strcmp(path, "/api/set")) {
    if (qget(q, "killswitch", v, sizeof v)) {
      touch_or_rm("nokillswitch", v[0] == '0');
      ev("Mod-Browser-Modus eingestellt: %s", v[0] == '0' ? "aus" : "an");
      if (v[0] == '0') net_up();
      else if (running) { net_up(); net_down(3); }
    }
    if (qget(q, "mmflags", v2, sizeof v2)) {      /* nur c d a i erlaubt */
      char fl[8]; int n = 0;
      for (size_t i = 0; v2[i] && n < 5; i++) if (strchr("di", v2[i]) && !memchr(fl, v2[i], (size_t)n)) fl[n++] = v2[i];
      fl[n] = 0;
      char fp[512]; snprintf(fp, sizeof fp, "%s/mmflags", g_base);
      write_text(fp, n ? fl : "-");
      ev("Test-Schalter gespeichert: %s (gilt ab dem naechsten Spielstart)", n ? fl : "(keine)");
    }
    if (qget(q, "addhost", v2, sizeof v2)) {      /* einzelnen erlaubten Host anhaengen (z. B. g-<ID>.modapi.io), doppelt nie */
      int okh = v2[0] != 0 && strlen(v2) < 90;
      for (size_t i = 0; v2[i]; i++) if (!(isalnum((unsigned char)v2[i]) || v2[i] == '.' || v2[i] == '-')) okh = 0;
      char hp[512];
      snprintf(hp, sizeof hp, "%s/blockhosts.txt", g_base);
      if (okh) {
        char all[2048] = ""; FILE *hf = fopen(hp, "r");
        size_t an = hf ? fread(all, 1, sizeof all - 100, hf) : 0; if (hf) fclose(hf); all[an] = 0;
        char needle[100]; snprintf(needle, sizeof needle, "\n%s\n", v2);
        char hay[2060]; snprintf(hay, sizeof hay, "\n%s\n", all);
        if (!strstr(hay, needle)) { strcat(all, an && all[an - 1] != '\n' ? "\n" : ""); strcat(all, v2); strcat(all, "\n"); write_text(hp, all); ev("Erlaubter Host hinzugefuegt: %s", v2); }
      }
    }
    if (qget(q, "blockhosts", v2, sizeof v2)) {   /* Komma-getrennt -> blockhosts.txt, nur Hostname-Zeichen */
      char out[400]; size_t j = 0;
      for (size_t i = 0; v2[i] && j + 2 < sizeof out; i++) {
        unsigned char c = (unsigned char)v2[i];
        if (isalnum(c) || c == '.' || c == '-') out[j++] = (char)c;
        else if ((c == ',' || c == ' ' || c == ';') && j && out[j - 1] != '\n') out[j++] = '\n';
      }
      out[j] = 0;
      char hp[512];
      snprintf(hp, sizeof hp, "%s/blockhosts.txt", g_base);
      if (j) write_text(hp, out); else unlink(hp);
      ev("Sperr-Hosts gespeichert");
    }
    if (qget(q, "mirror", v, sizeof v)) touch_or_rm("mirror", v[0] == '1');
    reply_text(fd, 200, "Gespeichert.");
  } else if (!strcmp(path, "/api/quit")) {
    reply_text(fd, 200, "SchneekettenMOD wird beendet. Das Netzwerk wird dabei wieder eingeschaltet.");
    g_quit = 1;
  } else if (!strcmp(path, "/api/sync")) {
    if (running) { sync_all(g_download0, msg, sizeof msg); reply_text(fd, 200, msg); }
    else reply_text(fd, 200, "SnowRunner laeuft nicht - die Mods werden beim naechsten Start installiert.");
  } else reply_text(fd, 404, "nicht gefunden");
  pthread_mutex_unlock(&g_lock);
}

static void *http_thread(void *arg) {
  int srv = (int)(long)arg;
  for (;;) {
    int fd = accept(srv, NULL, NULL);
    if (fd < 0) { sleep(1); continue; }
    struct timeval tv = { 30, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    handle(fd);
    shutdown(fd, SHUT_WR);
    close(fd);
  }
  return NULL;
}

/* Der HTTP-Port dient zugleich als Sperre gegen doppelten Start. */
static int http_listen(int port) {
  int s = socket(AF_INET, SOCK_STREAM, 0), one = 1;
  if (s < 0) return -1;
  setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
  struct sockaddr_in a;
  memset(&a, 0, sizeof a);
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_ANY);
  a.sin_port = htons(port);
  if (bind(s, (struct sockaddr *)&a, sizeof a) || listen(s, 8)) { close(s); return -1; }
  return s;
}

int main(void) {
  const char *e;
  int port = HTTP_PORT;
  if ((e = getenv("SCHNEEKETTENMOD_BASE")))    snprintf(g_base, sizeof g_base, "%s", e);
  if ((e = getenv("SCHNEEKETTENMOD_SANDBOX"))) snprintf(g_sandbox, sizeof g_sandbox, "%s", e);
  if ((e = getenv("SCHNEEKETTENMOD_USB")))     snprintf(g_usb, sizeof g_usb, "%s", e);
  if ((e = getenv("SCHNEEKETTENMOD_PORT")))    port = atoi(e);
  snprintf(g_src0, sizeof g_src0, "%s/mods", g_base);
  snprintf(g_tags, sizeof g_tags, "%s/tags", g_base);
  snprintf(g_sources[0], sizeof g_sources[0], "%s", g_src0);
  snprintf(g_sources[1], sizeof g_sources[1], "%s0/SchneekettenMOD/mods", g_usb);
  snprintf(g_sources[2], sizeof g_sources[2], "%s1/SchneekettenMOD/mods", g_usb);
  snprintf(g_inbox[0], sizeof g_inbox[0], "%s/inbox", g_base);
  snprintf(g_inbox[1], sizeof g_inbox[1], "%s0", g_usb);
  snprintf(g_inbox[2], sizeof g_inbox[2], "%s0/SchneekettenMOD", g_usb);
  snprintf(g_inbox[3], sizeof g_inbox[3], "%s1", g_usb);
  snprintf(g_inbox[4], sizeof g_inbox[4], "%s1/SchneekettenMOD", g_usb);
  signal(SIGPIPE, SIG_IGN);
  crc_init();

  int srv = http_listen(port);
  if (srv < 0) { notify("Laeuft bereits. Oberflaeche: http://<PS5-IP>:%d", port); return 0; }
  mkdirs(g_src0); mkdirs(g_tags); mkdirs(g_inbox[0]);

  /* Ereignisprotokoll: auf ca. 24 KB begrenzen (alte Haelfte verwerfen), dann anhaengen */
  char evp[400];
  snprintf(evp, sizeof evp, "%s/events.log", g_base);
  if (fsize(evp) > 24000) { char old[420]; snprintf(old, sizeof old, "%s.alt", evp); unlink(old); rename(evp, old); }
  g_evfd = open(evp, O_WRONLY | O_CREAT | O_APPEND, 0644);
  snprintf(g_alive, sizeof g_alive, "%s/alive.txt", g_base);
  {
    char prev[64];
    read_line(g_alive, prev, sizeof prev, "");
    if (!prev[0]) ev("v" VERSION " erster Start");
    else if (!strncmp(prev, "sauber", 6)) ev("v" VERSION " Start. Voriger Lauf: sauber beendet (%s)", prev + 6);
    else ev("v" VERSION " Start. Voriger Lauf: ABGEBROCHEN, zuletzt aktiv %s", prev);
  }
  { char lk[400]; snprintf(lk, sizeof lk, "%s/killswitch", g_base); unlink(lk); }   /* alte Modi entfernt */
  setsid();   /* eigene Sitzung: Signale an die Prozessgruppe des Spiels/Starters erreichen uns nicht */

  char title[32] = "PPSA04930", p[512];
  snprintf(p, sizeof p, "%s/title.txt", g_base);
  read_line(p, title, sizeof title, "PPSA04930");
  snprintf(g_download0, sizeof g_download0, "%s/%s_000/download0", g_sandbox, title);

  pthread_t th;
  pthread_create(&th, NULL, http_thread, (void *)(long)srv);
  notify("v" VERSION " gestartet. Oberflaeche: http://<PS5-IP>:%d", port);

  /* Laeuft weiter, bis der Beenden-Knopf (oder SIGTERM) kommt. SIGHUP (z. B. Ende einer Sitzung) ignorieren. */
  signal(SIGHUP, on_ignored);
  signal(SIGTERM, on_term);
  signal(SIGINT, on_term);
  signal(SIGSEGV, on_crash);
  signal(SIGBUS, on_crash);
  signal(SIGILL, on_crash);
  signal(SIGFPE, on_crash);
  signal(SIGABRT, on_crash);

  int running = 0;
  time_t last_dump = 0, last_alive = 0, last_block = 0, last_upd = 0;
  while (!g_quit) {
    if (g_sig) { int sg = g_sig; g_sig = 0; ev("Signal %d empfangen%s", sg, (sg == SIGHUP) ? " (ignoriert)" : ""); }
    if (time(NULL) - last_alive >= 10) {
      char tb[32]; struct tm tmv; time_t tn = time(NULL);
      localtime_r(&tn, &tmv);
      strftime(tb, sizeof tb, "%d.%m. %H:%M:%S", &tmv);
      write_text(g_alive, tb);
      last_alive = tn;
      char sn[200];
      net_snapshot(sn, sizeof sn);
      if (strcmp(sn, g_lastnet)) { ev("Netz geaendert: %s", sn); snprintf(g_lastnet, sizeof g_lastnet, "%s", sn); }
    }
    pthread_mutex_lock(&g_lock);
    int now = is_dir(g_download0);
    if (now && !running) {
      ev("SnowRunner gestartet (Kill-Switch: %s)", ks_name(ks_mode()));
      { char sn[200]; net_snapshot(sn, sizeof sn); ev("Netz vorher: %s", sn); }
      if (ks_mode()) { net_down(ks_mode()); char sn[200]; net_snapshot(sn, sizeof sn); ev("Netz nach Kill-Switch: %s", sn); }
      sync_all(g_download0, NULL, 0);
      last_dump = time(NULL) - 10;   /* erster Diagnose-Baum ca. 10 s nach dem Start */
    } else if (!now && running) {
      ev("SnowRunner beendet");
      net_up();
      char sn[200]; net_snapshot(sn, sizeof sn); ev("Netz nach Spielende: %s", sn);
    }
    running = now;
    pthread_mutex_unlock(&g_lock);
    if (running && g_mode == 3 && time(NULL) - last_block >= 300) { pthread_mutex_lock(&g_lock); block_refresh(&g_game_set, allow_list(), 1, 1); pthread_mutex_unlock(&g_lock); last_block = time(NULL); }
    if (time(NULL) - last_upd >= (g_upd_on ? 300 : 5)) { pthread_mutex_lock(&g_lock); upd_on(); pthread_mutex_unlock(&g_lock); last_upd = time(NULL); }   /* Update-Schutz: immer an */
    if (running && time(NULL) - last_dump >= 20) { dump_tree(); last_dump = time(NULL); }
    if (getenv("SCHNEEKETTENMOD_ONCE")) break;
    for (int i = 0; i < 20 && !g_quit; i++) usleep(100000);
  }

  /* Beenden: Netzwerk nie abgeschaltet zuruecklassen */
  pthread_mutex_lock(&g_lock);
  net_up();
  pthread_mutex_unlock(&g_lock);
  notify("SchneekettenMOD beendet.");
  { char tb[40], line[48]; struct tm tmv; time_t tn = time(NULL);
    localtime_r(&tn, &tmv); strftime(tb, sizeof tb, "%d.%m. %H:%M:%S", &tmv);
    snprintf(line, sizeof line, "sauber %s", tb);
    write_text(g_alive, line); }
  usleep(500000);   /* Antwort des Beenden-Knopfs noch ausliefern */
  return 0;
}
