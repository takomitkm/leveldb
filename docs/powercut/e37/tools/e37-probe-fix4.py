# Probe r4: default directory for the linked ops + baseline facts in op_start.
import sys
p = sys.argv[1]
s = open(p, encoding="utf-8", newline="").read()
edits = [
    # default directory: the linked ops live in e35/db like the E35 ops
    ('''  if (rel.empty() && (op == "sst" || op == "append" || op == "publish" ||
                      op == "prep")) {''',
     '''  if (rel.empty() && (op == "sst" || op == "append" || op == "publish" ||
                      op == "prep" || op == "lsync" || op == "lpub")) {'''),
    # lsync: record what the target looked like before LevelDB touched it
    ('''    Emit("op_start", "\\"op\\":\\"lsync\\",\\"target\\":\\"%s\\",\\"payload\\":%lu",
         JsonEscape(name).c_str(), payload);''',
     '''    /* Baseline facts for the classifier: the append target must be the
     * 25-byte seed MANIFEST-000002, the new-file target must not exist. */
    unsigned long long old_size = 0;
    BOOL existed = FALSE;
    {
      HANDLE h = CreateFileW(wpath.c_str(), FILE_READ_ATTRIBUTES,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
      if (h != INVALID_HANDLE_VALUE) {
        LARGE_INTEGER li;
        existed = TRUE;
        if (GetFileSizeEx(h, &li)) old_size = (unsigned long long)li.QuadPart;
        CloseHandle(h);
      }
    }
    Emit("op_start",
         "\\"op\\":\\"lsync\\",\\"target\\":\\"%s\\",\\"payload\\":%lu,"
         "\\"existed\\":%s,\\"old_size\\":%llu",
         JsonEscape(name).c_str(), payload, existed ? "true" : "false", old_size);'''),
    # lpub: the same baseline facts for the published name
    ('''    Emit("op_start", "\\"op\\":\\"lpub\\",\\"content\\":\\"MANIFEST-000003\\",\\"target\\":\\"%s\\"",
         JsonEscape(name).c_str());''',
     '''    unsigned long long old_size = 0;
    BOOL existed = FALSE;
    {
      HANDLE h = CreateFileW(wpath.c_str(), FILE_READ_ATTRIBUTES,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
      if (h != INVALID_HANDLE_VALUE) {
        LARGE_INTEGER li;
        existed = TRUE;
        if (GetFileSizeEx(h, &li)) old_size = (unsigned long long)li.QuadPart;
        CloseHandle(h);
      }
    }
    Emit("op_start",
         "\\"op\\":\\"lpub\\",\\"content\\":\\"MANIFEST-000003\\",\\"target\\":\\"%s\\","
         "\\"existed\\":%s,\\"old_size\\":%llu",
         JsonEscape(name).c_str(), existed ? "true" : "false", old_size);'''),
]
for old, new in edits:
    n = s.count(old)
    print("matches:", n, "|", old[:60].replace("\n", " "))
    if n != 1:
        sys.exit("edit anchor not unique")
    s = s.replace(old, new)
open(p, "w", encoding="utf-8", newline="").write(s)
print("edits applied")
