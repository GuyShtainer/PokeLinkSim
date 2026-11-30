/* host_walk -- see host_walk.h for why this is its own translation unit. */
#include "host_walk.h"

#include <dirent.h>
#include <sys/stat.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#define HOST_WALK_PATH_MAX 512

/* A provable upper bound on the recursion (golden rule 2)
 * -- matches tools/vsd_img.c's own list_walk() depth cap (the FAT short-path
 * practical ceiling). A template tree nested deeper than this is a setup
 * error, not silently truncated. */
#define HOST_WALK_MAX_DEPTH 16

/* Upper bound on the entries of ONE directory (golden rule 2): a template directory with
 * more is a setup error, reported as -1, never silently truncated. */
#define HOST_WALK_MAX_ENTRIES 4096

static int walk_rec(const char* root, const char* relprefix, host_walk_cb cb,
                    void* userdata, int depth);

static int name_cmp(const void* a, const void* b) {
  return strcmp(*(char* const*)a, *(char* const*)b);
}

/* Reads every entry name of `abspath` (without . and ..) into a malloc'd, strcmp-sorted
 * array. The visit order is therefore the same on every host and filesystem, which is
 * what makes the FAT image's directory order (and so the app's list order) reproducible.
 * Returns the count (>= 0), or -1; on success the caller frees each name and the array. */
static int read_sorted(const char* abspath, char*** out_names) {
  DIR* d = opendir(abspath);
  if (!d) return -1;
  char** names = (char**)malloc(HOST_WALK_MAX_ENTRIES * sizeof *names);
  if (!names) { closedir(d); return -1; }
  int count = 0;
  int failed = 0;
  struct dirent* de;
  while (!failed && (de = readdir(d)) != NULL) {
    if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
    if (count >= HOST_WALK_MAX_ENTRIES) { failed = 1; break; }
    names[count] = strdup(de->d_name);
    if (!names[count]) { failed = 1; break; }
    count++;
  }
  closedir(d);
  if (failed) {
    for (int i = 0; i < count; i++) free(names[i]);
    free(names);
    return -1;
  }
  qsort(names, (size_t)count, sizeof *names, name_cmp);
  *out_names = names;
  return count;
}

static int walk_entry(const char* root, const char* relprefix, const char* name,
                      host_walk_cb cb, void* userdata, int depth) {
  char relpath[HOST_WALK_PATH_MAX];
  char childabs[HOST_WALK_PATH_MAX];
  int n = relprefix[0] ? snprintf(relpath, sizeof relpath, "%s/%s", relprefix, name)
                       : snprintf(relpath, sizeof relpath, "%s", name);
  if (n < 0 || (size_t)n >= sizeof relpath) return -1;
  n = snprintf(childabs, sizeof childabs, "%s/%s", root, relpath);
  if (n < 0 || (size_t)n >= sizeof childabs) return -1;

  struct stat st;
  /* lstat, not stat -- stat() FOLLOWS a symlink, so a
   * symlink pointing at a regular file or directory was silently INCLUDED (its
   * target's own S_ISREG/S_ISDIR), the opposite of host_walk.h's own documented
   * "symlinks are skipped" contract. lstat() reports the link itself (S_ISLNK,
   * matched by neither branch below), which is what actually gets skipped. */
  if (lstat(childabs, &st) != 0) return -1;
  if (S_ISDIR(st.st_mode)) {
    int rc = cb(relpath, 1, userdata);
    return rc ? rc : walk_rec(root, relpath, cb, userdata, depth + 1);
  }
  if (S_ISREG(st.st_mode)) return cb(relpath, 0, userdata);
  return 0;   /* symlinks / device nodes / etc: silently skipped, see host_walk.h */
}

static int walk_rec(const char* root, const char* relprefix, host_walk_cb cb,
                    void* userdata, int depth) {
  if (depth > HOST_WALK_MAX_DEPTH) {
    fprintf(stderr, "host_walk: directory nesting too deep under %s (> %d)\n", root,
            HOST_WALK_MAX_DEPTH);
    return -1;
  }
  char abspath[HOST_WALK_PATH_MAX];
  int n = snprintf(abspath, sizeof abspath, "%s/%s", root, relprefix);
  if (n < 0 || (size_t)n >= sizeof abspath) return -1;

  char** names = NULL;
  int count = read_sorted(abspath, &names);
  if (count < 0) return -1;

  int rc = 0;
  for (int i = 0; i < count; i++) {
    if (rc == 0) rc = walk_entry(root, relprefix, names[i], cb, userdata, depth);
    free(names[i]);
  }
  free(names);
  return rc;
}

int host_walk_tree(const char* root, host_walk_cb cb, void* userdata) {
  return walk_rec(root, "", cb, userdata, 0);
}
