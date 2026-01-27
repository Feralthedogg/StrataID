/**
 * @file strata_persist.c
 * @brief Local persistence and inter-process locking utilities.
 *
 * This module provides the "boot era" persistence mechanism and a local
 * inter-process lock used to prevent multiple generators with the same
 * (node_id, gen_id) from running concurrently on the same machine.
 *
 * Concepts:
 *  - boot_path: a file path to a small text file storing a 16-bit boot era.
 *    Each initialization bumps the persisted value (mod 65536) and uses it
 *    in the ID layout to distinguish restarts.
 *  - lock file: a sibling file in the same directory as boot_path that is
 *    acquired exclusively (non-blocking) to prevent duplicated issuance.
 *
 * Platform behavior:
 *  - Windows: CreateDirectoryA for directory creation; LockFileEx for locking.
 *  - POSIX: mkdir for directory creation; flock for locking; fsync for durability.
 *
 * Error reporting:
 *  - A thread-local "last OS error" is stored for diagnostics and can be queried
 *    via ::strata_last_os_error.
 */

#include "strata_internal.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#if defined(_WIN32) || defined(_WIN64)
  #include <windows.h>
  /** @brief Thread-local storage for last OS error (Windows GetLastError). */
  static _Thread_local uint32_t g_last_os_err = 0;
  /** @brief Snapshot the current Windows error code into ::g_last_os_err. */
  static void set_last_err_win(void) { g_last_os_err = (uint32_t)GetLastError(); }
#else
  #include <errno.h>
  #include <fcntl.h>
  #include <unistd.h>
  #include <sys/file.h>
  #include <sys/stat.h>
  #include <sys/types.h>
  /** @brief Thread-local storage for last OS error (POSIX errno). */
  static _Thread_local uint32_t g_last_os_err = 0;
  /** @brief Snapshot the current errno value into ::g_last_os_err. */
  static void set_last_err_posix(void) { g_last_os_err = (uint32_t)errno; }
#endif

/**
 * @brief Return the last OS error captured by the persistence layer.
 *
 * This is intended to provide additional context after a persistence-related
 * API returns an error (e.g., lock conflict, I/O failure).
 *
 * On Windows, this value corresponds to ::GetLastError().
 * On POSIX, this value corresponds to ::errno.
 *
 * @return Thread-local last OS error code.
 *
 * @note The value is meaningful only after a failing persistence operation.
 */
uint32_t strata_last_os_error(void) { return g_last_os_err; }

/* ============================================================================
 * Directory utilities
 * ============================================================================ */

#if defined(_WIN32) || defined(_WIN64)

/**
 * @brief Create a directory path recursively (Windows).
 *
 * Equivalent to "mkdir -p" for Windows-style paths. Intermediate components are
 * created one by one. Existing directories are not treated as errors.
 *
 * @param path Directory path.
 * @return 0 on success, -1 on failure (and sets ::g_last_os_err).
 */
static int mkdir_p_win(const char* path) {
  if (!path || !path[0]) return -1;

  char tmp[MAX_PATH];
  size_t n = 0;
  for (; path[n] && n < sizeof(tmp)-1; n++) tmp[n] = path[n];
  tmp[n] = '\0';

  /* Skip drive prefix "C:\" to avoid attempting to create it. */
  size_t i = 0;
  if (n >= 3 && tmp[1] == ':' && (tmp[2] == '\\' || tmp[2] == '/')) {
    i = 3;
  }

  /* Normalize separators to backslashes. */
  for (size_t k = 0; k < n; k++) {
    if (tmp[k] == '/') tmp[k] = '\\';
  }

  /* Create intermediate directories. */
  for (; i < n; i++) {
    if (tmp[i] == '\\') {
      char saved = tmp[i];
      tmp[i] = '\0';
      if (tmp[0]) {
        if (!CreateDirectoryA(tmp, NULL)) {
          DWORD e = GetLastError();
          if (e != ERROR_ALREADY_EXISTS) {
            g_last_os_err = (uint32_t)e;
            tmp[i] = saved;
            return -1;
          }
        }
      }
      tmp[i] = saved;
    }
  }

  /* Create final directory. */
  if (!CreateDirectoryA(tmp, NULL)) {
    DWORD e = GetLastError();
    if (e != ERROR_ALREADY_EXISTS) { g_last_os_err = (uint32_t)e; return -1; }
  }
  return 0;
}

/**
 * @brief Ensure that the parent directory of a file path exists (Windows).
 *
 * @param file_path Full file path.
 * @return 0 on success, -1 on failure.
 */
static int ensure_parent_dir_win(const char* file_path) {
  char dir[MAX_PATH];
  size_t n = 0;
  for (; file_path[n] && n < sizeof(dir)-1; n++) dir[n] = file_path[n];
  dir[n] = '\0';

  char* sep = strrchr(dir, '\\');
  char* sep2 = strrchr(dir, '/');
  if (!sep || (sep2 && sep2 > sep)) sep = sep2;
  if (!sep) return 0;

  *sep = '\0';
  if (!dir[0]) return 0;
  return mkdir_p_win(dir);
}

#else /* POSIX */

/**
 * @brief Create a directory path recursively (POSIX).
 *
 * Best-effort: intermediate mkdir calls ignore errors (e.g., already exists).
 *
 * @param path Directory path.
 */
static void mkdir_p_posix(const char* path) {
  char tmp[512];
  size_t n = 0;
  for (; path[n] && n < sizeof(tmp)-1; n++) tmp[n] = path[n];
  tmp[n] = '\0';

  for (size_t i = 1; i < n; i++) {
    if (tmp[i] == '/') {
      tmp[i] = '\0';
      (void)mkdir(tmp, 0755);
      tmp[i] = '/';
    }
  }
  (void)mkdir(tmp, 0755);
}

/**
 * @brief Ensure that the parent directory of a file path exists (POSIX).
 *
 * @param file_path Full file path.
 */
static void ensure_parent_dir_posix(const char* file_path) {
  char dir[512];
  size_t n = 0;
  for (; file_path[n] && n < sizeof(dir)-1; n++) dir[n] = file_path[n];
  dir[n] = '\0';

  char* sep = strrchr(dir, '/');
  if (!sep) return;
  *sep = '\0';
  if (!dir[0]) return;
  mkdir_p_posix(dir);
}
#endif

/* ============================================================================
 * Default boot path resolution
 * ============================================================================ */

/**
 * @brief Compute and create a default boot_path location.
 *
 * If the caller does not provide a boot_path, this function chooses a sensible
 * per-user/per-system location and ensures the parent directory exists.
 *
 * Windows:
 *  - Uses %ProgramData%\\StrataID\\state\\boot_era.txt
 *
 * POSIX:
 *  - Prefers $XDG_STATE_HOME/strata-id/state
 *  - then $XDG_RUNTIME_DIR/strata-id/state
 *  - then $HOME/.local/state/strata-id/state
 *  - finally falls back to /tmp/strata-id/state (best-effort)
 *
 * @param out Output buffer.
 * @param cap Output buffer capacity in bytes.
 * @return 0 on success, -1 on failure (and sets last OS error where applicable).
 */
static int default_boot_path(char* out, size_t cap) {
#if defined(_WIN32) || defined(_WIN64)
  char progdata[MAX_PATH];
  DWORD n = GetEnvironmentVariableA("ProgramData", progdata, (DWORD)sizeof(progdata));
  if (n == 0 || n >= sizeof(progdata)) { set_last_err_win(); return -1; }

  char dir[MAX_PATH];
  _snprintf(dir, sizeof(dir), "%s\\StrataID\\state", progdata);

  if (mkdir_p_win(dir) != 0) { set_last_err_win(); return -1; }

  _snprintf(out, cap, "%s\\StrataID\\state\\boot_era.txt", progdata);
  return 0;
#else
  const char* state   = getenv("XDG_STATE_HOME");
  const char* runtime = getenv("XDG_RUNTIME_DIR");
  const char* home    = getenv("HOME");

  char dir[512];

  if (state && state[0]) {
    snprintf(dir, sizeof(dir), "%s/strata-id/state", state);
  } else if (runtime && runtime[0]) {
    snprintf(dir, sizeof(dir), "%s/strata-id/state", runtime);
  } else if (home && home[0]) {
    snprintf(dir, sizeof(dir), "%s/.local/state/strata-id/state", home);
  } else {
    /* Best-effort fallback for very minimal environments. */
    snprintf(dir, sizeof(dir), "/tmp/strata-id/state");
  }

  mkdir_p_posix(dir);
  snprintf(out, cap, "%s/boot_era.txt", dir);
  return 0;
#endif
}

/* ============================================================================
 * Boot era persistence
 * ============================================================================ */

/**
 * @brief Atomically bump the persisted boot era (mod 65536) and return it.
 *
 * The boot era is stored as a small text file containing an unsigned integer.
 * Each initialization increments the value and writes it back, then returns the
 * updated era (lower 16 bits).
 *
 * Concurrency:
 *  - Windows: exclusive open (share mode 0) serves as mutual exclusion.
 *  - POSIX: file is protected by an exclusive flock during read/modify/write.
 *
 * Durability:
 *  - Windows: FlushFileBuffers is used after writing.
 *  - POSIX: fsync is used after writing.
 *
 * @param path    Full path to the boot era file.
 * @param out_era Output boot era (16-bit).
 * @return 0 on success, negative value on failure (platform-specific subcodes).
 *
 * @note On failure, ::g_last_os_err is updated when possible.
 */
static int boot_era_bump_local(const char* path, uint16_t* out_era) {
#if defined(_WIN32) || defined(_WIN64)
  if (ensure_parent_dir_win(path) != 0) { set_last_err_win(); return -1; }

  HANDLE h = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, NULL);
  if (h == INVALID_HANDLE_VALUE) { set_last_err_win(); return -1; }

  DWORD readn = 0;
  char buf[64] = {0};
  if (!ReadFile(h, buf, (DWORD)sizeof(buf)-1, &readn, NULL)) { set_last_err_win(); CloseHandle(h); return -2; }

  unsigned long v = 0;
  if (readn > 0) v = strtoul(buf, NULL, 10);
  v = (v + 1) & 0xFFFFu;

  if (SetFilePointer(h, 0, NULL, FILE_BEGIN) == INVALID_SET_FILE_POINTER) { set_last_err_win(); CloseHandle(h); return -3; }
  if (!SetEndOfFile(h)) { set_last_err_win(); CloseHandle(h); return -4; }

  char outbuf[64];
  int len = _snprintf(outbuf, sizeof(outbuf), "%lu\n", v);
  if (len <= 0) { CloseHandle(h); return -5; }

  DWORD writen = 0;
  if (!WriteFile(h, outbuf, (DWORD)len, &writen, NULL)) { set_last_err_win(); CloseHandle(h); return -6; }
  if (!FlushFileBuffers(h)) { set_last_err_win(); CloseHandle(h); return -7; }
  CloseHandle(h);

  *out_era = (uint16_t)v;
  return 0;
#else
  ensure_parent_dir_posix(path);

  int fd = open(path, O_RDWR | O_CREAT, 0644);
  if (fd < 0) { set_last_err_posix(); return -1; }

  if (flock(fd, LOCK_EX) != 0) { set_last_err_posix(); close(fd); return -2; }

  char buf[64] = {0};
  ssize_t n = read(fd, buf, (ssize_t)sizeof(buf)-1);
  if (n < 0) { set_last_err_posix(); flock(fd, LOCK_UN); close(fd); return -3; }

  unsigned long v = 0;
  if (n > 0) v = strtoul(buf, NULL, 10);
  v = (v + 1) & 0xFFFFu;

  if (lseek(fd, 0, SEEK_SET) < 0) { set_last_err_posix(); flock(fd, LOCK_UN); close(fd); return -4; }
  if (ftruncate(fd, 0) != 0) { set_last_err_posix(); flock(fd, LOCK_UN); close(fd); return -5; }

  char outbuf[64];
  int len = snprintf(outbuf, sizeof(outbuf), "%lu\n", v);
  if (len <= 0) { flock(fd, LOCK_UN); close(fd); return -6; }

  if (write(fd, outbuf, (size_t)len) != len) { set_last_err_posix(); flock(fd, LOCK_UN); close(fd); return -7; }
  if (fsync(fd) != 0) { set_last_err_posix(); flock(fd, LOCK_UN); close(fd); return -8; }

  flock(fd, LOCK_UN);
  close(fd);

  *out_era = (uint16_t)v;
  return 0;
#endif
}

/* ============================================================================
 * Lock file helpers
 * ============================================================================ */

/**
 * @brief Compute the lock file path associated with a boot era path.
 *
 * The lock file is created in the same directory as @p boot, and is specific
 * to the (node_id, gen_id) tuple:
 *  - strata_%06x_%02x.lock
 *
 * @param boot    Boot era file path.
 * @param out     Output buffer for lock path.
 * @param cap     Output buffer capacity.
 * @param node_id Node identifier.
 * @param gen_id  Generator identifier (8-bit).
 * @return 0 on success.
 */
static int lockfile_path_from_boot(const char* boot, char* out, size_t cap,
                                   uint32_t node_id, uint8_t gen_id) {
  char base[1024];
  strncpy(base, boot, sizeof(base) - 1);
  base[sizeof(base) - 1] = '\0';

#if defined(_WIN32) || defined(_WIN64)
  char* sep = strrchr(base, '\\');
  char* sep2 = strrchr(base, '/');
  if (!sep || (sep2 && sep2 > sep)) sep = sep2;
#else
  char* sep = strrchr(base, '/');
#endif
  if (sep) *sep = '\0';
  else { base[0]='.'; base[1]='\0'; }

#if defined(_WIN32) || defined(_WIN64)
  _snprintf(out, cap, "%s\\strata_%06x_%02x.lock", base, (unsigned)(node_id & 0xFFFFFFu), (unsigned)gen_id);
#else
  snprintf(out, cap, "%s/strata_%06x_%02x.lock", base, (unsigned)(node_id & 0xFFFFFFu), (unsigned)gen_id);
#endif
  return 0;
}

/**
 * @brief Acquire the local inter-process lock for a (node_id, gen_id) pair.
 *
 * The lock is non-blocking; if it is already held by another process, the
 * function returns an error.
 *
 * Windows:
 *  - Open/Create lock file with sharing allowing reads.
 *  - Use LockFileEx with FAIL_IMMEDIATELY.
 *
 * POSIX:
 *  - Open/Create lock file.
 *  - Use flock(LOCK_EX | LOCK_NB).
 *
 * @param h        Output lock handle.
 * @param boot_path Boot era file path (used to locate lock directory).
 * @param node_id  Node identifier.
 * @param gen_id   Generator identifier.
 * @return 0 on success, negative on failure (subcodes -1/-2).
 *
 * @note On failure, ::g_last_os_err is updated where possible.
 */
static int acquire_lock_local(strata_lock_handle_t* h, const char* boot_path, uint32_t node_id, uint8_t gen_id) {
  char p[1024];
  lockfile_path_from_boot(boot_path, p, sizeof(p), node_id, gen_id);

#if defined(_WIN32) || defined(_WIN64)
  (void)ensure_parent_dir_win(p);

  HANDLE fh = CreateFileA(p, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL,
                          OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
  if (fh == INVALID_HANDLE_VALUE) { set_last_err_win(); return -1; }

  OVERLAPPED ov = {0};
  if (!LockFileEx(fh, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0,
                  MAXDWORD, MAXDWORD, &ov)) {
    set_last_err_win();
    CloseHandle(fh);
    return -2;
  }
  h->h = (void*)fh;
  return 0;
#else
  int fd = open(p, O_RDWR | O_CREAT, 0644);
  if (fd < 0) { set_last_err_posix(); return -1; }

  if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
    set_last_err_posix();
    close(fd);
    return -2;
  }
  h->fd = fd;
  return 0;
#endif
}

/**
 * @brief Release a previously acquired local inter-process lock.
 *
 * @param h Lock handle to release.
 *
 * @note Safe to call on an "empty" handle (NULL/invalid fd), depending on platform.
 */
static void release_lock_local(strata_lock_handle_t* h) {
#if defined(_WIN32) || defined(_WIN64)
  if (h->h) {
    HANDLE fh = (HANDLE)h->h;
    OVERLAPPED ov = {0};
    (void)UnlockFileEx(fh, 0, MAXDWORD, MAXDWORD, &ov);
    CloseHandle(fh);
    h->h = NULL;
  }
#else
  if (h->fd >= 0) {
    (void)flock(h->fd, LOCK_UN);
    close(h->fd);
    h->fd = -1;
  }
#endif
}

/* ============================================================================
 * Boot path resolution
 * ============================================================================ */

/**
 * @brief Resolve a boot_path into a concrete file path.
 *
 * If @p boot_path is non-NULL and non-empty, it is copied into @p out.
 * Otherwise, a platform-default boot_path is computed.
 *
 * @param boot_path Optional boot_path provided by caller.
 * @param out       Output buffer.
 * @param cap       Output buffer capacity.
 * @return 0 on success, -1 on failure.
 */
static int resolve_boot_path(const char* boot_path, char* out, size_t cap) {
  if (!out || cap == 0) return -1;
  if (boot_path && boot_path[0]) {
    strncpy(out, boot_path, cap - 1);
    out[cap - 1] = '\0';
    return 0;
  }
  return default_boot_path(out, cap);
}

/* ============================================================================
 * Public internal entry points (called from generator code)
 * ============================================================================ */

/**
 * @brief Initialize persistence for a single generator.
 *
 * Resolves the boot path, bumps/loads the boot era, and initializes the lock handle.
 *
 * @param g         Generator instance.
 * @param boot_path Optional boot_path.
 * @return ::STRATA_OK on success, otherwise ::STRATA_ERR_PERSIST.
 */
int strata__persist_init_id(strata_gen_t* g, const char* boot_path) {
  char p[512];
  if (resolve_boot_path(boot_path, p, sizeof(p)) != 0) return STRATA_ERR_PERSIST;
  if (boot_era_bump_local(p, &g->boot_era) != 0) return STRATA_ERR_PERSIST;

#if !defined(_WIN32) && !defined(_WIN64)
  g->lock_handle.fd = -1;
#else
  g->lock_handle.h = NULL;
#endif
  return STRATA_OK;
}

/**
 * @brief Initialize persistence for a shared generator.
 *
 * Resolves the boot path, bumps/loads the boot era, and initializes the lock handle.
 *
 * @param s         Shared generator instance.
 * @param boot_path Optional boot_path.
 * @return ::STRATA_OK on success, otherwise ::STRATA_ERR_PERSIST.
 */
int strata__persist_init_shared(strata_shared_t* s, const char* boot_path) {
  char p[512];
  if (resolve_boot_path(boot_path, p, sizeof(p)) != 0) return STRATA_ERR_PERSIST;
  if (boot_era_bump_local(p, &s->boot_era) != 0) return STRATA_ERR_PERSIST;

#if !defined(_WIN32) && !defined(_WIN64)
  s->lock_handle.fd = -1;
#else
  s->lock_handle.h = NULL;
#endif
  return STRATA_OK;
}

/**
 * @brief Acquire local inter-process lock for a single generator.
 *
 * @param g         Generator instance.
 * @param boot_path Optional boot_path.
 * @return ::STRATA_OK on success.
 * @return ::STRATA_ERR_PERSIST if boot path resolution fails.
 * @return ::STRATA_ERR_LOCK_CONFLICT if the lock is already held or lock acquisition fails.
 */
int strata__persist_lock_id(strata_gen_t* g, const char* boot_path) {
  char p[512];
  if (resolve_boot_path(boot_path, p, sizeof(p)) != 0) return STRATA_ERR_PERSIST;
  if (acquire_lock_local(&g->lock_handle, p, g->node_id, g->gen_id) != 0) return STRATA_ERR_LOCK_CONFLICT;
  return STRATA_OK;
}

/**
 * @brief Acquire local inter-process lock for a shared generator.
 *
 * @param s         Shared generator instance.
 * @param boot_path Optional boot_path.
 * @return ::STRATA_OK on success.
 * @return ::STRATA_ERR_PERSIST if boot path resolution fails.
 * @return ::STRATA_ERR_LOCK_CONFLICT if the lock is already held or lock acquisition fails.
 */
int strata__persist_lock_shared(strata_shared_t* s, const char* boot_path) {
  char p[512];
  if (resolve_boot_path(boot_path, p, sizeof(p)) != 0) return STRATA_ERR_PERSIST;
  if (acquire_lock_local(&s->lock_handle, p, s->node_id, s->gen_id) != 0) return STRATA_ERR_LOCK_CONFLICT;
  return STRATA_OK;
}

/**
 * @brief Close persistence resources for a single generator.
 *
 * Releases the local inter-process lock (if held). Does not delete any files.
 *
 * @param g Generator instance.
 */
void strata__persist_close_id(strata_gen_t* g) { release_lock_local(&g->lock_handle); }

/**
 * @brief Close persistence resources for a shared generator.
 *
 * Releases the local inter-process lock (if held). Does not delete any files.
 *
 * @param s Shared generator instance.
 */
void strata__persist_close_shared(strata_shared_t* s) { release_lock_local(&s->lock_handle); }
