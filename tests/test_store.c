/* test_store.c -- the annotation database: the base of a note, the journal, and the proof that the journal replays to the state at
 * every step.  Copyright (C) 2026 David Walther. GPL-3.0-or-later. */
#define _POSIX_C_SOURCE 200809L
#include "testlib.h"
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static sqlite3 *raw(void) {                                       /* the database as another program (the sqlite3 shell) would open it */
    char dir[1024]; winmore_data_dir(dir, sizeof dir);
    char path[1100]; snprintf(path, sizeof path, "%s/winmore.db", dir);
    sqlite3 *db = NULL; if (sqlite3_open(path, &db) != SQLITE_OK) FAIL("cannot open %s", path);
    return db;
}
static char *dump(long upto) { sb_t b; sb_init(&b); const char *e = store_state_dump(upto, &b); if (e) FAIL("dump: %s", e); return sb_detach(&b, NULL); }
static long head(void) { long h = 0; const char *e = store_journal_head(&h); if (e) FAIL("head: %s", e); return h; }

/* random operations, the state taken after each, then the journal replayed to every one of those steps */
static void t_the_journal_replays_to_every_step(void) {
    srand(7);
    enum { STEPS = 300 };
    long seqs[STEPS]; char *states[STEPS]; long ids[STEPS]; size_t nid = 0, n = 0;
    store_set_actor("test");
    while (n < STEPS) {
        int op = rand() % 6;
        if (op <= 2 || nid == 0) {
            char note[40], text[64]; snprintf(note, sizeof note, "note %zu", n); snprintf(text, sizeof text, "text version %d\n", rand() % 5);
            long id = 0; const char *e = store_add("/tmp/f.txt", 1 + rand() % 9, 1, 1 + rand() % 9, 4, "text", "sel", NULL, note, rand() % 3 ? "note" : "slop", text, strlen(text), &id);
            if (e) FAIL("add: %s", e);
            ids[nid++] = id;
        } else if (op == 3) { const char *e = store_set_deleted(ids[rand() % nid], rand() % 2); if (e) FAIL("del: %s", e); }
        else if (op == 4) { const char *e = store_set_status(ids[rand() % nid], rand() % 2 ? "done" : "open"); if (e) FAIL("status: %s", e); }
        else { const char *e = store_add_review("/tmp/f.txt", "program", NULL, "proposals", "1,2", rand() % 5, rand() % 5, 0, rand() % 2, NULL, "n"); if (e) FAIL("review: %s", e); }
        seqs[n] = head(); states[n] = dump(-1); n++;
    }
    CHECK(seqs[STEPS - 1] > seqs[0]);
    for (size_t i = 0; i < n; i++) { char *r = dump(seqs[i]); if (strcmp(r, states[i])) FAIL("replay to step %zu (journal entry %ld) differs from the state then:\n got   [%.200s]\n wanted [%.200s]", i, seqs[i], r, states[i]); free(r); }
    for (size_t i = 0; i < n; i++) free(states[i]);
}

static void t_the_journal_cannot_be_edited(void) {
    long id = 0; store_set_actor("test");
    CHECK(store_add("/tmp/g.txt", 1, 1, 1, 3, "text", "ab", NULL, "x", "note", "abc\n", 4, &id) == NULL);
    sqlite3 *db = raw(); char *m = NULL;
    CHECK(sqlite3_exec(db, "UPDATE journal SET who = 'someone else'", NULL, NULL, &m) != SQLITE_OK); CHECK_CONTAINS(m, "append-only"); sqlite3_free(m); m = NULL;
    CHECK(sqlite3_exec(db, "DELETE FROM journal", NULL, NULL, &m) != SQLITE_OK); CHECK_CONTAINS(m, "append-only"); sqlite3_free(m); m = NULL;
    CHECK(sqlite3_exec(db, "UPDATE texts SET body = x'00'", NULL, NULL, &m) != SQLITE_OK); sqlite3_free(m); m = NULL;
    CHECK(sqlite3_exec(db, "DELETE FROM texts", NULL, NULL, &m) != SQLITE_OK); sqlite3_free(m); m = NULL;
    /* a change made behind the program's back is still journalled, as 'external', and still replays */
    long before = head();
    CHECK(sqlite3_exec(db, "UPDATE annotations SET note = 'changed by hand' WHERE id = (SELECT max(id) FROM annotations)", NULL, NULL, &m) == SQLITE_OK);
    sqlite3_close(db);
    CHECK_INT(head(), before + 1);
    sb_t j; sb_init(&j); CHECK(store_journal_json(&j, 1) == NULL); CHECK_CONTAINS(j.s, "\"who\":\"external\""); CHECK_CONTAINS(j.s, "changed by hand"); CHECK_CONTAINS(j.s, "\"before\":"); sb_free(&j);
    char *a = dump(head()), *b = dump(-1); CHECK_STR(a, b); free(a); free(b);
}

static void t_a_note_keeps_the_text_it_was_made_against(void) {
    const char *t1 = "The first draft.\n", *t2 = "The second draft, longer.\n";
    long a = 0, b = 0, c = 0; store_set_actor("test");
    CHECK(store_add("/tmp/h.txt", 1, 1, 1, 4, "text", "The", NULL, "n1", "note", t1, strlen(t1), &a) == NULL);
    CHECK(store_add("/tmp/h.txt", 1, 1, 1, 4, "text", "The", NULL, "n2", "note", t1, strlen(t1), &b) == NULL);
    CHECK(store_add("/tmp/h.txt", 1, 5, 1, 11, "text", "second", NULL, "n3", "note", t2, strlen(t2), &c) == NULL);
    sb_t l; sb_init(&l); CHECK(store_list_json(&l, "/tmp/h.txt", 0) == NULL);
    char id1[96], id2[96]; store_text_id(t1, strlen(t1), id1, sizeof id1); store_text_id(t2, strlen(t2), id2, sizeof id2);
    CHECK(strcmp(id1, id2) != 0); CHECK_CONTAINS(l.s, id1); CHECK_CONTAINS(l.s, id2); sb_free(&l);
    char *d; size_t n; CHECK(store_text_get(id1, &d, &n) == NULL); CHECK_STR(d, t1); CHECK_INT(n, strlen(t1)); free(d);
    CHECK(store_text_get(id2, &d, &n) == NULL); CHECK_STR(d, t2); free(d);
    CHECK(store_text_get("fnv64-none", &d, &n) == NULL); CHECK(d == NULL);
    sqlite3 *db = raw(); sqlite3_stmt *st; CHECK(sqlite3_prepare_v2(db, "SELECT count(*) FROM texts WHERE id = ?1", -1, &st, NULL) == SQLITE_OK);
    sqlite3_bind_text(st, 1, id1, -1, SQLITE_STATIC); CHECK(sqlite3_step(st) == SQLITE_ROW); CHECK_INT(sqlite3_column_int(st, 0), 1); sqlite3_finalize(st); sqlite3_close(db);   /* two notes, one kept text */
}

/* a database made before the journal and the base existed gets both, and what it held is the start of the journal */
static void t_an_old_database_is_taken_over(void) {
    char dir[1024]; winmore_data_dir(dir, sizeof dir);
    char path[1100]; snprintf(path, sizeof path, "%s/winmore.db", dir); remove(path);
    sqlite3 *db = raw();
    CHECK(sqlite3_exec(db, "CREATE TABLE annotations (id INTEGER PRIMARY KEY AUTOINCREMENT, file TEXT NOT NULL, created TEXT NOT NULL, row_beg INTEGER, col_beg INTEGER, row_end INTEGER, col_end INTEGER,"
        " scope TEXT NOT NULL, selected_text TEXT, paragraphs TEXT, note TEXT NOT NULL, deleted INTEGER NOT NULL DEFAULT 0);"
        "INSERT INTO annotations (file, created, scope, note) VALUES ('/a', '2026-01-01T00:00:00Z', 'file', 'old one'), ('/a', '2026-01-02T00:00:00Z', 'file', 'old two');", NULL, NULL, NULL) == SQLITE_OK);
    sqlite3_close(db);
    long id = 0; store_set_actor("test");
    CHECK(store_add("/a", 0, 0, 0, 0, "file", NULL, NULL, "new", "keep", "t\n", 2, &id) == NULL);
    CHECK_INT(id, 3);
    sb_t j; sb_init(&j); CHECK(store_journal_json(&j, 0) == NULL); CHECK_CONTAINS(j.s, "\"who\":\"import\""); CHECK_CONTAINS(j.s, "old two"); CHECK_CONTAINS(j.s, "\"who\":\"test\""); sb_free(&j);
    CHECK(store_set_status(1, "done") == NULL);
    char *a = dump(head()), *b = dump(-1); CHECK_STR(a, b); CHECK_CONTAINS(a, "\"base\":null"); free(a); free(b);
    char *first = dump(2); CHECK(strstr(first, "old two") && !strstr(first, "\"note\":\"new\"")); free(first);        /* the state after the two imports */
}

/* a column added to the table later is journalled too: the triggers are made again from the table's own columns */
static void t_a_new_column_is_never_left_out_of_the_journal(void) {
    sqlite3 *db = raw(); CHECK(sqlite3_exec(db, "ALTER TABLE annotations ADD COLUMN extra TEXT", NULL, NULL, NULL) == SQLITE_OK); sqlite3_close(db);
    store_set_actor("test");
    CHECK(store_set_status(1, "open") == NULL);                    /* the next open of the database sees the new column and remakes the triggers */
    db = raw(); CHECK(sqlite3_exec(db, "UPDATE annotations SET extra = 'kept in the journal' WHERE id = 1", NULL, NULL, NULL) == SQLITE_OK); sqlite3_close(db);
    sb_t j; sb_init(&j); CHECK(store_journal_json(&j, 1) == NULL); CHECK_CONTAINS(j.s, "kept in the journal"); sb_free(&j);
    char *a = dump(head()), *b = dump(-1); CHECK_STR(a, b); free(a); free(b);
}

int main(void) {
    testlib_init_noserver();
    static const testcase tests[] = {
        { "the_journal_replays_to_every_step", t_the_journal_replays_to_every_step, 0 },
        { "the_journal_cannot_be_edited", t_the_journal_cannot_be_edited, 0 },
        { "a_note_keeps_the_text_it_was_made_against", t_a_note_keeps_the_text_it_was_made_against, 0 },
        { "an_old_database_is_taken_over", t_an_old_database_is_taken_over, 0 },
        { "a_new_column_is_never_left_out_of_the_journal", t_a_new_column_is_never_left_out_of_the_journal, 0 },
    };
    return run_tests(tests, sizeof tests / sizeof *tests) ? 1 : 0;
}
