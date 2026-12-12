/* store.c -- the annotation database (SQLite).  Copyright (C) 2026 David Walther.  GPL-3.0-or-later.
 *
 * One table, annotations: the file, when it was made, where it is (row and column of the beginning and of the end -- the same
 * coordinates edits use: rows and columns from 1, code points, the end excluded), what kind of thing it covers, the selected text,
 * and the note.  scope is 'text' (inside one paragraph: selected_text is kept), 'paragraphs' (several paragraphs: only which ones,
 * in `paragraphs`, are kept) or 'file' (the whole file: no position).  Nothing is ever deleted: `deleted` hides a note, and it can
 * be brought back.  Statements are always prepared and bound, never built from text.
 */
#define _POSIX_C_SOURCE 200809L
#include "winmore.h"
#include <sqlite3.h>
#include <stdio.h>
#include <string.h>

static char g_err[320];

static const char *fail(sqlite3 *db, const char *what) {
    snprintf(g_err, sizeof g_err, "%s: %s", what, db ? sqlite3_errmsg(db) : "no database");
    return g_err;
}

/* ---- the journal -------------------------------------------------------------------------------------------------------
 * Every insert, update and delete of the annotations and reviews tables is written to `journal` by triggers inside the database,
 * so no code path (and no other program, such as the sqlite3 shell) can change them unrecorded.  An entry holds the time, who made
 * the change, the table, the key, and the whole row before and after as JSON.  The journal cannot be edited or deleted from (the
 * triggers abort).  The state tables are a cache of it: store_state_dump(seq) rebuilds the state as it was after entry seq, and the
 * tests prove that it equals the live state after every step.  `who` is set by the program inside the same transaction as the change
 * (journal_ctx); a change made any other way is recorded as 'external'.  The triggers are built from the tables' own columns, and
 * made again whenever the columns change, so a new column can never be left out of the journal.
 * `texts` is the other kept thing: the text a note was made against, by content id, written once and never changed (triggers abort
 * an update or delete), so the file as it was being revised can always be shown again. */
static const char *g_actor = "winmore";
void store_set_actor(const char *who) { g_actor = (who && *who) ? who : "winmore"; }

static const char *const JTABLES[] = { "annotations", "reviews" };

static int exec_sql(sqlite3 *db, const char *sql) { char *m = NULL; int rc = sqlite3_exec(db, sql, NULL, NULL, &m); if (rc != SQLITE_OK) { snprintf(g_err, sizeof g_err, "%s", m ? m : "sql"); } sqlite3_free(m); return rc == SQLITE_OK; }

/* "'id',NEW.id,'file',NEW.file,..." for a table, from its present columns */
static int json_cols(sqlite3 *db, const char *table, const char *prefix, sb_t *out) {
    char sql[160]; snprintf(sql, sizeof sql, "PRAGMA table_info(%s)", table);
    sqlite3_stmt *st = NULL; if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK) return 0;
    int n = 0;
    while (sqlite3_step(st) == SQLITE_ROW) { const char *c = (const char *)sqlite3_column_text(st, 1); sb_printf(out, "%s'%s',%s%s", n++ ? "," : "", c, prefix, c); }
    sqlite3_finalize(st); return n;
}

static const char *journal_setup(sqlite3 *db) {
    sb_t sig; sb_init(&sig);
    for (size_t t = 0; t < sizeof JTABLES / sizeof *JTABLES; t++) { sb_printf(&sig, "%s:", JTABLES[t]); json_cols(db, JTABLES[t], "", &sig); sb_putc(&sig, ';'); }
    /* already set up for these columns?  then nothing is written here (readers do not take the write lock) */
    sqlite3_stmt *st = NULL; int same = 0;
    if (sqlite3_prepare_v2(db, "SELECT cols FROM journal_ctx WHERE id = 1", -1, &st, NULL) == SQLITE_OK) {
        if (sqlite3_step(st) == SQLITE_ROW) { const char *c = (const char *)sqlite3_column_text(st, 0); same = c && !strcmp(c, sig.s); }
        sqlite3_finalize(st);
    }
    if (same) { sb_free(&sig); return NULL; }
    sb_t o; sb_init(&o);
    sb_puts(&o, "BEGIN IMMEDIATE;"
        "CREATE TABLE IF NOT EXISTS journal (seq INTEGER PRIMARY KEY AUTOINCREMENT, ts TEXT NOT NULL, who TEXT NOT NULL, tbl TEXT NOT NULL,"
        " key INTEGER NOT NULL, op TEXT NOT NULL CHECK (op IN ('insert','update','delete')), before TEXT, after TEXT);"
        "CREATE TABLE IF NOT EXISTS journal_ctx (id INTEGER PRIMARY KEY CHECK (id = 1), who TEXT NOT NULL, cols TEXT NOT NULL DEFAULT '');"
        "INSERT OR IGNORE INTO journal_ctx (id, who) VALUES (1, 'external');"
        "CREATE TABLE IF NOT EXISTS texts (id TEXT PRIMARY KEY, first_seen TEXT NOT NULL, bytes INTEGER NOT NULL, body BLOB NOT NULL);"
        "CREATE TRIGGER IF NOT EXISTS journal_no_update BEFORE UPDATE ON journal BEGIN SELECT RAISE(ABORT, 'the journal is append-only'); END;"
        "CREATE TRIGGER IF NOT EXISTS journal_no_delete BEFORE DELETE ON journal BEGIN SELECT RAISE(ABORT, 'the journal is append-only'); END;"
        "CREATE TRIGGER IF NOT EXISTS texts_no_update BEFORE UPDATE ON texts BEGIN SELECT RAISE(ABORT, 'a kept text is never changed'); END;"
        "CREATE TRIGGER IF NOT EXISTS texts_no_delete BEFORE DELETE ON texts BEGIN SELECT RAISE(ABORT, 'a kept text is never removed'); END;");
    for (size_t t = 0; t < sizeof JTABLES / sizeof *JTABLES; t++) {
        const char *tb = JTABLES[t]; sb_t nw, ol, pl; sb_init(&nw); sb_init(&ol); sb_init(&pl);
        json_cols(db, tb, "NEW.", &nw); json_cols(db, tb, "OLD.", &ol); json_cols(db, tb, "", &pl);
        const char *ts = "strftime('%Y-%m-%dT%H:%M:%fZ','now')", *who = "(SELECT who FROM journal_ctx WHERE id = 1)";
        sb_printf(&o, "DROP TRIGGER IF EXISTS %s_j_ins; DROP TRIGGER IF EXISTS %s_j_upd; DROP TRIGGER IF EXISTS %s_j_del;", tb, tb, tb);
        sb_printf(&o, "CREATE TRIGGER %s_j_ins AFTER INSERT ON %s BEGIN INSERT INTO journal (ts, who, tbl, key, op, before, after) VALUES (%s, %s, '%s', NEW.id, 'insert', NULL, json_object(%s)); END;", tb, tb, ts, who, tb, nw.s);
        sb_printf(&o, "CREATE TRIGGER %s_j_upd AFTER UPDATE ON %s BEGIN INSERT INTO journal (ts, who, tbl, key, op, before, after) VALUES (%s, %s, '%s', NEW.id, 'update', json_object(%s), json_object(%s)); END;", tb, tb, ts, who, tb, ol.s, nw.s);
        sb_printf(&o, "CREATE TRIGGER %s_j_del AFTER DELETE ON %s BEGIN INSERT INTO journal (ts, who, tbl, key, op, before, after) VALUES (%s, %s, '%s', OLD.id, 'delete', json_object(%s), NULL); END;", tb, tb, ts, who, tb, ol.s);
        /* rows that were there before the journal: entered as inserts made by 'import', so a replay from the beginning is complete */
        sb_printf(&o, "INSERT INTO journal (ts, who, tbl, key, op, before, after) SELECT strftime('%%Y-%%m-%%dT%%H:%%M:%%fZ','now'), 'import', '%s', id, 'insert', NULL, json_object(%s) FROM %s t"
                      " WHERE NOT EXISTS (SELECT 1 FROM journal WHERE tbl = '%s' AND key = t.id) ORDER BY id;", tb, pl.s, tb, tb);
        /* a table whose columns changed: every row whose JSON is no longer what the journal last said gets an 'update' by 'schema', so the replay stays equal */
        sb_printf(&o, "INSERT INTO journal (ts, who, tbl, key, op, before, after) SELECT strftime('%%Y-%%m-%%dT%%H:%%M:%%fZ','now'), 'schema', '%s', id, 'update',"
                      " (SELECT after FROM journal WHERE tbl = '%s' AND key = t.id ORDER BY seq DESC LIMIT 1), json_object(%s) FROM %s t"
                      " WHERE json_object(%s) IS NOT (SELECT after FROM journal WHERE tbl = '%s' AND key = t.id ORDER BY seq DESC LIMIT 1) ORDER BY id;", tb, tb, pl.s, tb, pl.s, tb);
        sb_free(&nw); sb_free(&ol); sb_free(&pl);
    }
    sb_puts(&o, "UPDATE journal_ctx SET cols = ");
    { char *q = sqlite3_mprintf("%Q", sig.s); sb_puts(&o, q); sqlite3_free(q); }
    sb_puts(&o, " WHERE id = 1; COMMIT;");
    int ok = exec_sql(db, o.s);
    if (!ok) { char *m = NULL; sqlite3_exec(db, "ROLLBACK", NULL, NULL, &m); sqlite3_free(m); }
    sb_free(&o); sb_free(&sig);
    return ok ? NULL : g_err;
}

static const char *open_db(sqlite3 **db) {
    char dir[1024]; winmore_data_dir(dir, sizeof dir);
    char path[1100]; snprintf(path, sizeof path, "%s/winmore.db", dir);
    if (sqlite3_open_v2(path, db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL) != SQLITE_OK) {
        const char *e = fail(*db, "cannot open the annotation database"); sqlite3_close(*db); *db = NULL; return e;
    }
    sqlite3_busy_timeout(*db, 3000);                      /* several winmore servers may use the file at once */
    const char *schema =
        "CREATE TABLE IF NOT EXISTS annotations ("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " file TEXT NOT NULL,"
        " created TEXT NOT NULL,"
        " row_beg INTEGER, col_beg INTEGER, row_end INTEGER, col_end INTEGER,"
        " scope TEXT NOT NULL CHECK (scope IN ('text','paragraphs','file')),"
        " selected_text TEXT, paragraphs TEXT,"
        " note TEXT NOT NULL,"
        " deleted INTEGER NOT NULL DEFAULT 0,"
        " kind TEXT NOT NULL DEFAULT 'note' CHECK (kind IN ('note','slop','keep')),"
        " status TEXT NOT NULL DEFAULT 'open' CHECK (status IN ('open','done')))";
    const char *reviews_schema =
        "CREATE TABLE IF NOT EXISTS reviews ("
        " id INTEGER PRIMARY KEY AUTOINCREMENT, file TEXT NOT NULL, created TEXT NOT NULL,"
        " backend TEXT, model TEXT, scope TEXT, annotations TEXT,"
        " accepted INTEGER, rejected INTEGER, pending INTEGER, written INTEGER, commit_hash TEXT, note TEXT)";
    char *msg = NULL;
    if (sqlite3_exec(*db, reviews_schema, NULL, NULL, &msg) != SQLITE_OK) {
        snprintf(g_err, sizeof g_err, "cannot prepare the annotation database: %s", msg ? msg : "?");
        sqlite3_free(msg); sqlite3_close(*db); *db = NULL; return g_err;
    }
    if (sqlite3_exec(*db, schema, NULL, NULL, &msg) != SQLITE_OK) {
        snprintf(g_err, sizeof g_err, "cannot prepare the annotation database: %s", msg ? msg : "?");
        sqlite3_free(msg); sqlite3_close(*db); *db = NULL; return g_err;
    }
    /* A database made before kinds and status existed: add the columns (existing notes become open notes). */
    int has_kind = 0, has_status = 0;
    sqlite3_stmt *pi = NULL;
    if (sqlite3_prepare_v2(*db, "PRAGMA table_info(annotations)", -1, &pi, NULL) == SQLITE_OK) {
        while (sqlite3_step(pi) == SQLITE_ROW) {
            const char *col = (const char *)sqlite3_column_text(pi, 1);
            if (col && !strcmp(col, "kind")) has_kind = 1;
            if (col && !strcmp(col, "status")) has_status = 1;
        }
        sqlite3_finalize(pi);
    }
    if (!has_kind && sqlite3_exec(*db, "ALTER TABLE annotations ADD COLUMN kind TEXT NOT NULL DEFAULT 'note' CHECK (kind IN ('note','slop','keep'))", NULL, NULL, &msg) != SQLITE_OK) {
        snprintf(g_err, sizeof g_err, "cannot upgrade the annotation database: %s", msg ? msg : "?"); sqlite3_free(msg); sqlite3_close(*db); *db = NULL; return g_err;
    }
    if (!has_status && sqlite3_exec(*db, "ALTER TABLE annotations ADD COLUMN status TEXT NOT NULL DEFAULT 'open' CHECK (status IN ('open','done'))", NULL, NULL, &msg) != SQLITE_OK) {
        snprintf(g_err, sizeof g_err, "cannot upgrade the annotation database: %s", msg ? msg : "?"); sqlite3_free(msg); sqlite3_close(*db); *db = NULL; return g_err;
    }
    int has_base = 0;
    if (sqlite3_prepare_v2(*db, "PRAGMA table_info(annotations)", -1, &pi, NULL) == SQLITE_OK) {
        while (sqlite3_step(pi) == SQLITE_ROW) { const char *col = (const char *)sqlite3_column_text(pi, 1); if (col && !strcmp(col, "base")) has_base = 1; }
        sqlite3_finalize(pi);
    }
    if (!has_base && sqlite3_exec(*db, "ALTER TABLE annotations ADD COLUMN base TEXT", NULL, NULL, &msg) != SQLITE_OK) {   /* the id of the text the note was made against (see texts) */
        snprintf(g_err, sizeof g_err, "cannot upgrade the annotation database: %s", msg ? msg : "?"); sqlite3_free(msg); sqlite3_close(*db); *db = NULL; return g_err;
    }
    const char *je = journal_setup(*db);
    if (je) { sqlite3_close(*db); *db = NULL; return je; }
    return NULL;
}

static void bind_text_or_null(sqlite3_stmt *st, int i, const char *s) {
    if (s) sqlite3_bind_text(st, i, s, -1, SQLITE_TRANSIENT); else sqlite3_bind_null(st, i);
}
static void bind_long_or_null(sqlite3_stmt *st, int i, long v, int present) {
    if (present) sqlite3_bind_int64(st, i, v); else sqlite3_bind_null(st, i);
}

/* every change is one transaction that says who makes it (see the journal above) */
static const char *tx_begin(sqlite3 *db) {
    if (!exec_sql(db, "BEGIN IMMEDIATE")) return g_err;
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db, "UPDATE journal_ctx SET who = ?1 WHERE id = 1", -1, &st, NULL) != SQLITE_OK) { const char *e = fail(db, "cannot start a change"); exec_sql(db, "ROLLBACK"); return e; }
    sqlite3_bind_text(st, 1, g_actor, -1, SQLITE_TRANSIENT); int rc = sqlite3_step(st); sqlite3_finalize(st);
    if (rc != SQLITE_DONE) { const char *e = fail(db, "cannot start a change"); exec_sql(db, "ROLLBACK"); return e; }
    return NULL;
}
static const char *tx_end(sqlite3 *db, int ok) {
    if (!ok) { exec_sql(db, "ROLLBACK"); return NULL; }
    if (!exec_sql(db, "UPDATE journal_ctx SET who = 'external' WHERE id = 1") || !exec_sql(db, "COMMIT")) { const char *e = fail(db, "cannot finish the change"); exec_sql(db, "ROLLBACK"); return e; }
    return NULL;
}

/* The content id of a text: what a note's `base` holds. */
void store_text_id(const char *p, size_t n, char *buf, size_t bn) {
    unsigned long long h = 1469598103934665603ULL;
    for (size_t i = 0; i < n; i++) { h ^= (unsigned char)p[i]; h *= 1099511628211ULL; }
    snprintf(buf, bn, "fnv64-%016llx-%zu", h, n);
}

/* Add a note.  r1 == 0 means no position (scope 'file').  text is the text the note was made against (its content id goes in `base`, and
 * the text is kept once in `texts`).  Returns NULL and the new id, or an error message. */
const char *store_add(const char *file, long r1, long c1, long r2, long c2, const char *scope, const char *selected,
                      const char *paragraphs, const char *note, const char *kind, const char *text, size_t textlen, long *id) {
    sqlite3 *db; const char *err = open_db(&db); if (err) return err;
    if ((err = tx_begin(db))) { sqlite3_close(db); return err; }
    char base[96] = ""; sqlite3_stmt *st = NULL;
    if (text) {
        store_text_id(text, textlen, base, sizeof base);
        if (sqlite3_prepare_v2(db, "INSERT OR IGNORE INTO texts (id, first_seen, bytes, body) VALUES (?1, strftime('%Y-%m-%dT%H:%M:%fZ','now'), ?2, ?3)", -1, &st, NULL) != SQLITE_OK) { err = fail(db, "cannot keep the text"); tx_end(db, 0); sqlite3_close(db); return err; }
        sqlite3_bind_text(st, 1, base, -1, SQLITE_TRANSIENT); sqlite3_bind_int64(st, 2, (sqlite3_int64)textlen); sqlite3_bind_blob64(st, 3, textlen ? text : "", textlen, SQLITE_TRANSIENT);
        int rc = sqlite3_step(st); sqlite3_finalize(st); st = NULL;
        if (rc != SQLITE_DONE) { err = fail(db, "cannot keep the text"); tx_end(db, 0); sqlite3_close(db); return err; }
    }
    if (sqlite3_prepare_v2(db,
            "INSERT INTO annotations (file, created, row_beg, col_beg, row_end, col_end, scope, selected_text, paragraphs, note, kind, base)"
            " VALUES (?1, strftime('%Y-%m-%dT%H:%M:%SZ','now'), ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11)", -1, &st, NULL) != SQLITE_OK) {
        err = fail(db, "cannot save the note"); tx_end(db, 0); sqlite3_close(db); return err;
    }
    int pos = r1 > 0;
    bind_text_or_null(st, 1, file);
    bind_long_or_null(st, 2, r1, pos); bind_long_or_null(st, 3, c1, pos); bind_long_or_null(st, 4, r2, pos); bind_long_or_null(st, 5, c2, pos);
    bind_text_or_null(st, 6, scope); bind_text_or_null(st, 7, selected); bind_text_or_null(st, 8, paragraphs); bind_text_or_null(st, 9, note ? note : ""); bind_text_or_null(st, 10, kind ? kind : "note");
    bind_text_or_null(st, 11, base[0] ? base : NULL);
    if (sqlite3_step(st) != SQLITE_DONE) err = fail(db, "cannot save the note");
    else if (id) *id = (long)sqlite3_last_insert_rowid(db);
    sqlite3_finalize(st);
    const char *e2 = tx_end(db, err == NULL); if (e2) err = e2;
    sqlite3_close(db);
    return err;
}

static void put_col_text(sb_t *b, sqlite3_stmt *st, int i) {
    if (sqlite3_column_type(st, i) == SQLITE_NULL) sb_puts(b, "null");
    else { const char *s = (const char *)sqlite3_column_text(st, i); json_put_string(b, s ? s : "", s ? strlen(s) : 0); }
}
static void put_col_num(sb_t *b, sqlite3_stmt *st, int i) {
    if (sqlite3_column_type(st, i) == SQLITE_NULL) sb_puts(b, "null"); else sb_printf(b, "%lld", (long long)sqlite3_column_int64(st, i));
}

/* A JSON array of the notes of one file (file == NULL: of every file), hidden ones only if include_deleted. */
const char *store_list_json(sb_t *out, const char *file, int include_deleted) {
    sqlite3 *db; const char *err = open_db(&db); if (err) return err;
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db,
            "SELECT id, file, created, row_beg, col_beg, row_end, col_end, scope, selected_text, paragraphs, note, deleted, kind, status, base"
            " FROM annotations WHERE (?1 IS NULL OR file = ?1) AND (?2 OR deleted = 0)"
            " ORDER BY file, COALESCE(row_beg, 0), COALESCE(col_beg, 0), id", -1, &st, NULL) != SQLITE_OK) {
        err = fail(db, "cannot read the notes"); sqlite3_close(db); return err;
    }
    bind_text_or_null(st, 1, file); sqlite3_bind_int(st, 2, include_deleted ? 1 : 0);
    sb_putc(out, '[');
    int first = 1;
    while (sqlite3_step(st) == SQLITE_ROW) {
        if (!first) sb_putc(out, ',');
        first = 0;
        sb_printf(out, "{\"id\":%lld,\"file\":", (long long)sqlite3_column_int64(st, 0)); put_col_text(out, st, 1);
        sb_puts(out, ",\"created\":"); put_col_text(out, st, 2);
        sb_puts(out, ",\"r1\":"); put_col_num(out, st, 3); sb_puts(out, ",\"c1\":"); put_col_num(out, st, 4);
        sb_puts(out, ",\"r2\":"); put_col_num(out, st, 5); sb_puts(out, ",\"c2\":"); put_col_num(out, st, 6);
        sb_puts(out, ",\"scope\":"); put_col_text(out, st, 7);
        sb_puts(out, ",\"text\":"); put_col_text(out, st, 8);
        sb_puts(out, ",\"paragraphs\":"); put_col_text(out, st, 9);
        sb_puts(out, ",\"note\":"); put_col_text(out, st, 10);
        sb_printf(out, ",\"deleted\":%s", sqlite3_column_int(st, 11) ? "true" : "false");
        sb_puts(out, ",\"kind\":"); put_col_text(out, st, 12);
        sb_puts(out, ",\"status\":"); put_col_text(out, st, 13);
        sb_puts(out, ",\"base\":"); put_col_text(out, st, 14); sb_putc(out, '}');
    }
    sb_putc(out, ']');
    sqlite3_finalize(st); sqlite3_close(db);
    return NULL;
}

/* Hide a note (deleted = 1) or bring it back (deleted = 0).  Nothing is removed from the database. */
static const char *update_note(long id, const char *sql, const char *text, int num) {
    sqlite3 *db; const char *err = open_db(&db); if (err) return err;
    if ((err = tx_begin(db))) { sqlite3_close(db); return err; }
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK) { err = fail(db, "cannot update the note"); tx_end(db, 0); sqlite3_close(db); return err; }
    if (text) sqlite3_bind_text(st, 1, text, -1, SQLITE_TRANSIENT); else sqlite3_bind_int(st, 1, num);
    sqlite3_bind_int64(st, 2, id);
    if (sqlite3_step(st) != SQLITE_DONE) err = fail(db, "cannot update the note");
    else if (sqlite3_changes(db) == 0) { snprintf(g_err, sizeof g_err, "no note number %ld", id); err = g_err; }
    sqlite3_finalize(st);
    const char *e2 = tx_end(db, err == NULL); if (e2) err = e2;
    sqlite3_close(db);
    return err;
}
const char *store_set_deleted(long id, int deleted) { return update_note(id, "UPDATE annotations SET deleted = ?1 WHERE id = ?2", NULL, deleted ? 1 : 0); }

/* Mark a note done (its change was accepted) or open again.  Like hiding, this never removes anything. */
const char *store_set_status(long id, const char *status) {
    if (!status || (strcmp(status, "open") && strcmp(status, "done"))) return "status must be open or done";
    return update_note(id, "UPDATE annotations SET status = ?1 WHERE id = ?2", status, 0);
}

/* One row per finished review: what was asked, what was accepted, and whether and how it was written and committed. */
const char *store_add_review(const char *file, const char *backend, const char *model, const char *scope, const char *annotations,
                             long accepted, long rejected, long pending, int written, const char *commit, const char *note) {
    sqlite3 *db; const char *err = open_db(&db); if (err) return err;
    if ((err = tx_begin(db))) { sqlite3_close(db); return err; }
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db,
            "INSERT INTO reviews (file, created, backend, model, scope, annotations, accepted, rejected, pending, written, commit_hash, note)"
            " VALUES (?1, strftime('%Y-%m-%dT%H:%M:%SZ','now'), ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11)", -1, &st, NULL) != SQLITE_OK) {
        err = fail(db, "cannot record the review"); tx_end(db, 0); sqlite3_close(db); return err;
    }
    bind_text_or_null(st, 1, file); bind_text_or_null(st, 2, backend); bind_text_or_null(st, 3, model); bind_text_or_null(st, 4, scope);
    bind_text_or_null(st, 5, annotations); sqlite3_bind_int64(st, 6, accepted); sqlite3_bind_int64(st, 7, rejected); sqlite3_bind_int64(st, 8, pending);
    sqlite3_bind_int(st, 9, written ? 1 : 0); bind_text_or_null(st, 10, commit); bind_text_or_null(st, 11, note);
    if (sqlite3_step(st) != SQLITE_DONE) err = fail(db, "cannot record the review");
    sqlite3_finalize(st);
    const char *e2 = tx_end(db, err == NULL); if (e2) err = e2;
    sqlite3_close(db);
    return err;
}

/* The text a note was made against, by its base id; NULL data and no error if it was never kept. */
const char *store_text_get(const char *id, char **data, size_t *len) {
    *data = NULL; *len = 0;
    sqlite3 *db; const char *err = open_db(&db); if (err) return err;
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db, "SELECT body FROM texts WHERE id = ?1", -1, &st, NULL) != SQLITE_OK) { err = fail(db, "cannot read the text"); sqlite3_close(db); return err; }
    sqlite3_bind_text(st, 1, id, -1, SQLITE_TRANSIENT);
    if (sqlite3_step(st) == SQLITE_ROW) { size_t n = (size_t)sqlite3_column_bytes(st, 0); const void *b = sqlite3_column_blob(st, 0); *data = xmalloc(n + 1); if (n) memcpy(*data, b, n); (*data)[n] = 0; *len = n; }
    sqlite3_finalize(st); sqlite3_close(db);
    return NULL;
}

/* The state of the notes and reviews, one line per row ("table TAB key TAB json"), as it is now (upto < 0) or as it was after journal
 * entry `upto`, rebuilt from the journal alone.  The two must be equal at every step (the tests check it). */
const char *store_state_dump(long upto, sb_t *out) {
    sqlite3 *db; const char *err = open_db(&db); if (err) return err;
    sqlite3_stmt *st = NULL;
    if (upto >= 0) {
        if (sqlite3_prepare_v2(db, "SELECT j.tbl, j.key, j.after FROM journal j WHERE j.op <> 'delete' AND j.seq = (SELECT max(seq) FROM journal WHERE tbl = j.tbl AND key = j.key AND seq <= ?1) ORDER BY j.tbl, j.key", -1, &st, NULL) != SQLITE_OK) { err = fail(db, "cannot replay the journal"); sqlite3_close(db); return err; }
        sqlite3_bind_int64(st, 1, upto);
        while (sqlite3_step(st) == SQLITE_ROW) sb_printf(out, "%s\t%lld\t%s\n", sqlite3_column_text(st, 0), (long long)sqlite3_column_int64(st, 1), sqlite3_column_text(st, 2));
        sqlite3_finalize(st);
    } else {
        for (size_t t = 0; t < sizeof JTABLES / sizeof *JTABLES; t++) {
            sb_t pl; sb_init(&pl); json_cols(db, JTABLES[t], "", &pl);
            char sql[3000]; snprintf(sql, sizeof sql, "SELECT id, json_object(%s) FROM %s ORDER BY id", pl.s, JTABLES[t]); sb_free(&pl);
            if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK) { err = fail(db, "cannot read the state"); sqlite3_close(db); return err; }
            while (sqlite3_step(st) == SQLITE_ROW) sb_printf(out, "%s\t%lld\t%s\n", JTABLES[t], (long long)sqlite3_column_int64(st, 0), sqlite3_column_text(st, 1));
            sqlite3_finalize(st);
        }
    }
    sqlite3_close(db);
    return NULL;
}

const char *store_journal_head(long *seq) {
    sqlite3 *db; const char *err = open_db(&db); if (err) return err;
    sqlite3_stmt *st = NULL; *seq = 0;
    if (sqlite3_prepare_v2(db, "SELECT COALESCE(max(seq), 0) FROM journal", -1, &st, NULL) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW) *seq = (long)sqlite3_column_int64(st, 0);
    sqlite3_finalize(st); sqlite3_close(db);
    return NULL;
}

/* The last `limit` entries (0: all) as a JSON array, newest last; only those of `file` if given and they are notes of it. */
const char *store_journal_json(sb_t *out, long limit) {
    sqlite3 *db; const char *err = open_db(&db); if (err) return err;
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db, "SELECT seq, ts, who, tbl, key, op, before, after FROM (SELECT * FROM journal ORDER BY seq DESC LIMIT CASE WHEN ?1 > 0 THEN ?1 ELSE -1 END) ORDER BY seq", -1, &st, NULL) != SQLITE_OK) { err = fail(db, "cannot read the journal"); sqlite3_close(db); return err; }
    sqlite3_bind_int64(st, 1, limit);
    sb_putc(out, '['); int first = 1;
    while (sqlite3_step(st) == SQLITE_ROW) {
        if (!first) sb_putc(out, ',');
        first = 0;
        sb_printf(out, "{\"seq\":%lld,\"ts\":", (long long)sqlite3_column_int64(st, 0)); put_col_text(out, st, 1);
        sb_puts(out, ",\"who\":"); put_col_text(out, st, 2); sb_puts(out, ",\"table\":"); put_col_text(out, st, 3);
        sb_printf(out, ",\"key\":%lld,\"op\":", (long long)sqlite3_column_int64(st, 4)); put_col_text(out, st, 5);
        sb_puts(out, ",\"before\":"); put_col_text(out, st, 6); sb_puts(out, ",\"after\":"); put_col_text(out, st, 7); sb_putc(out, '}');
    }
    sb_putc(out, ']');
    sqlite3_finalize(st); sqlite3_close(db);
    return NULL;
}
