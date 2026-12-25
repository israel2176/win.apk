// android.database.sqlite.SQLiteStatement -- precompiled SQL statement.
// As of v1.0.102, backed by sqlite3_stmt* via NativeSqlite + inherits
// the bind* family from SQLiteProgram (which mirrors AOSP's class
// hierarchy: SQLiteClosable -> SQLiteProgram -> SQLiteStatement).
//
// Returned by SQLiteDatabase.compileStatement. Apps call bindXxx
// (inherited) to set parameters, then execute / executeInsert /
// executeUpdateDelete / simpleQueryForLong / simpleQueryForString
// depending on the expected result shape.
package android.database.sqlite;

import com.macapk.loader.NativeSqlite;

public class SQLiteStatement extends SQLiteProgram {

    /** No-DB constructor: bind/execute become no-ops. Kept so existing
     *  test paths that new'd a raw stmt don't NPE. */
    public SQLiteStatement() { super(null, 0L); }

    /** Real ctor used by SQLiteDatabase.compileStatement. The sql text is
     *  carried so toString() and the bind-index range check can see it. */
    SQLiteStatement(SQLiteDatabase db, long stmt, String sql) { super(db, stmt, sql); }

    /** Step a statement that is NOT supposed to produce rows, with AOSP's
     *  executeNonQuery semantics (core/jni/android_database_SQLiteConnection.cpp):
     *  a SQLITE_ROW from execute / executeInsert / executeUpdateDelete is an
     *  ERROR, not a shrug. That is why db.execSQL("SELECT 1") throws on real
     *  Android -- execSQL routes through executeUpdateDelete -- and it is the
     *  guard rail that stops an app silently running a query for no result and
     *  then wondering where its rows went. Returns sqlite's rc for the caller
     *  to follow up with changes()/last_insert_rowid(). */
    private void stepNonQuery() {
        int rc = NativeSqlite.nativeStep(stmt);
        if (rc == NativeSqlite.SQLITE_DONE) {
            return;
        }
        long handle = (db != null) ? db.macapkDbHandle() : 0L;
        String err = (handle != 0) ? NativeSqlite.nativeErrmsg(handle) : "(no db)";
        int code = (handle != 0) ? NativeSqlite.nativeErrcode(handle) : rc;
        NativeSqlite.nativeReset(stmt);
        if (rc == NativeSqlite.SQLITE_ROW) {
            throw new SQLiteException(
                "Queries can be performed using SQLiteDatabase query or rawQuery methods only.");
        }
        throw exceptionForRc(code, err, null);
    }

    // The three write-execute paths below run OUTSIDE SQLiteDatabase's
    // synchronized methods (Room's compiled-statement inserts call them
    // directly), so each one takes the database monitor and waits out any
    // OTHER thread's open transaction first (macapkAwaitTxConnection).
    // Without that, a bare write from thread B lands INSIDE thread A's
    // uncommitted transaction on our single connection and silently commits
    // or rolls back with it; on AOSP the write would block acquiring the
    // non-WAL pool's one connection until A finished. Taking the monitor
    // around the step also closes the race where a BEGIN slips in between
    // the ownership check and the step. Reads (simpleQueryFor*) are
    // deliberately not gated; see the transactions comment block in
    // SQLiteDatabase.
    public void execute() {
        acquireReference();
        try {
            if (stmt == 0) return;
            if (db != null) {
                synchronized (db) {
                    db.macapkAwaitTxConnection();
                    stepNonQuery();
                    NativeSqlite.nativeReset(stmt);
                }
                return;
            }
            stepNonQuery();
            NativeSqlite.nativeReset(stmt);
        } finally { releaseReference(); }
    }
    public long executeInsert() {
        acquireReference();
        try {
            if (stmt == 0 || db == null) return -1;
            synchronized (db) {
            db.macapkAwaitTxConnection();
            stepNonQuery();
            long handle = db.macapkDbHandle();
            // AOSP executeForLastInsertedRowId: "err == SQLITE_DONE &&
            // sqlite3_changes(db) > 0 ? sqlite3_last_insert_rowid(db) : -1".
            // The changes() test is what makes INSERT OR IGNORE answer -1 when
            // the conflicting row was left alone, instead of handing back the
            // rowid of whatever unrelated insert happened last. Sync clients
            // branch on exactly that -1.
            int changed = NativeSqlite.nativeChanges(handle);
            long row = (changed > 0) ? NativeSqlite.nativeLastInsertRowid(handle) : -1L;
            NativeSqlite.nativeReset(stmt);
            return row;
            }
        } finally { releaseReference(); }
    }
    public int executeUpdateDelete() {
        acquireReference();
        try {
            if (stmt == 0 || db == null) return 0;
            synchronized (db) {
            db.macapkAwaitTxConnection();
            stepNonQuery();
            int changes = NativeSqlite.nativeChanges(db.macapkDbHandle());
            NativeSqlite.nativeReset(stmt);
            return changes;
            }
        } finally { releaseReference(); }
    }
    public long simpleQueryForLong() {
        acquireReference();
        try {
            if (stmt == 0) return 0;
            int rc = NativeSqlite.nativeStep(stmt);
            if (rc != NativeSqlite.SQLITE_ROW) {
                if (rc != NativeSqlite.SQLITE_DONE) throw stepFailure(stmt);
                // AOSP throws SQLiteDoneException when a query that is
                // expected to yield exactly one row returns none (so callers
                // can distinguish "no rows" from a legitimate value of 0).
                // DatabaseUtils.longForQuery propagates this to the app, just
                // like real Android.
                NativeSqlite.nativeReset(stmt);
                throw new SQLiteDoneException();
            }
            long v = NativeSqlite.nativeColumnLong(stmt, 0);
            NativeSqlite.nativeReset(stmt);
            return v;
        } finally { releaseReference(); }
    }
    public String simpleQueryForString() {
        acquireReference();
        try {
            if (stmt == 0) return null;
            int rc = NativeSqlite.nativeStep(stmt);
            if (rc != NativeSqlite.SQLITE_ROW) {
                if (rc != NativeSqlite.SQLITE_DONE) throw stepFailure(stmt);
                // AOSP throws SQLiteDoneException for an empty result (see
                // simpleQueryForLong). null is reserved for a row whose first
                // column is genuinely NULL, not for "no row".
                NativeSqlite.nativeReset(stmt);
                throw new SQLiteDoneException();
            }
            String s;
            if (NativeSqlite.nativeColumnType(stmt, 0) == NativeSqlite.SQLITE_BLOB) {
                // AOSP reads this cell with sqlite3_column_text16, which runs
                // the blob's bytes through sqlite's UTF-8 -> UTF-16 decoder and
                // maps every malformed sequence to U+FFFD. Our
                // nativeColumnString does not, so a blob containing a byte that
                // is not valid UTF-8 came back as the Latin-1 character
                // instead of the replacement character. new String(byte[],
                // UTF_8) uses CodingErrorAction.REPLACE, which is the same
                // rule. Note this is deliberately NOT the cursor's answer:
                // Cursor.getString on a BLOB throws (see SQLiteCursorImpl),
                // because that path goes through the CursorWindow instead.
                byte[] b = NativeSqlite.nativeColumnBlob(stmt, 0);
                s = (b == null) ? null : new String(b, java.nio.charset.StandardCharsets.UTF_8);
            } else {
                s = NativeSqlite.nativeColumnString(stmt, 0);
            }
            NativeSqlite.nativeReset(stmt);
            return s;
        } finally { releaseReference(); }
    }
    /** AOSP simpleQueryForBlobFileDescriptor: returns a
     *  ParcelFileDescriptor opened on the first cell's blob (an ashmem
     *  region on real Android). Mac.apk has no ashmem / file-descriptor
     *  blob backing -- blobs are read inline -- so this honestly returns
     *  null (no descriptor available), matching the "no row" return
     *  shape callers handle. */
    public android.os.ParcelFileDescriptor simpleQueryForBlobFileDescriptor() {
        return null;
    }

    /** AOSP routes close() through SQLiteClosable's refcount and finalizes in
     *  onAllReferencesReleased. The distinction is observable: every execute /
     *  query method above opens with acquireReference(), which throws
     *  IllegalStateException("attempt to re-open an already-closed object")
     *  once the count has reached zero. Finalizing directly from close() (as
     *  this did) left a statement whose methods quietly answered 0 / null
     *  after it had been closed, so a use-after-close read as an empty result
     *  instead of as the bug it is. */
    @Override
    protected void onAllReferencesReleased() {
        if (stmt != 0) {
            NativeSqlite.nativeFinalize(stmt);
            stmt = 0;
        }
    }

    /** AOSP SQLiteStatement.toString (SQLiteStatement.java:161-164). Apps and
     *  crash reports print statements; the default Object.toString gave an
     *  identity hash where the sql belongs. */
    @Override public String toString() {
        return "SQLiteProgram: " + getSql();
    }

    /** A step that failed, as AOSP reports it; the statement is reset. */
    static RuntimeException stepFailure(long stmt) {
        long handle = NativeSqlite.nativeDbHandle(stmt);
        RuntimeException e = exceptionForRc(NativeSqlite.nativeErrcode(handle),
                NativeSqlite.nativeErrmsg(handle), null);
        NativeSqlite.nativeReset(stmt);
        return e;
    }

    /** A statement that did not compile, as AOSP reports it. */
    static RuntimeException prepareFailure(long dbHandle, String sql) {
        return exceptionForRc(NativeSqlite.nativeErrcode(dbHandle), NativeSqlite.nativeLastExecError(),
                ", while compiling: " + sql);
    }

    /** AOSP's throw_sqlite3_exception (core/jni/android_database_SQLiteCommon.cpp): the exception
     *  class by the primary result code and the message, "<sqlite's> (code <n> <name>)[: <more>]".
     *  Apps catch the classes and read the code out of the message. */
    static RuntimeException exceptionForRc(int rc, String detail, String more) {
        String msg = (detail != null ? detail : "unknown error") + " (code " + rc + " " + codeName(rc) + ")"
                + (more != null ? ": " + more : "");
        switch (rc & 0xFF) {
            case 3:  return new SQLiteAccessPermException(msg);
            case 4:  return new SQLiteAbortException(msg);
            case 5:  return new SQLiteDatabaseLockedException(msg);
            case 6:  return new SQLiteTableLockedException(msg);
            case 7:  return new SQLiteOutOfMemoryException(msg);
            case 8:  return new SQLiteReadOnlyDatabaseException(msg);
            case 9:  return new android.os.OperationCanceledException(msg);
            case 10: return new SQLiteDiskIOException(msg);
            case 11:
            case 26: return new SQLiteDatabaseCorruptException(msg);
            case 13: return new SQLiteFullException(msg);
            case 14: return new SQLiteCantOpenDatabaseException(msg);
            case 18: return new SQLiteBlobTooBigException(msg);
            case 19: return new SQLiteConstraintException(msg);
            case 20: return new SQLiteDatatypeMismatchException(msg);
            case 21: return new SQLiteMisuseException(msg);
            case 25: return new SQLiteBindOrColumnIndexOutOfRangeException(msg);
            default: return new SQLiteException(msg);
        }
    }

    private static final String[] CODES = {"OK", "ERROR", "INTERNAL", "PERM", "ABORT", "BUSY", "LOCKED", "NOMEM",
            "READONLY", "INTERRUPT", "IOERR", "CORRUPT", "NOTFOUND", "FULL", "CANTOPEN", "PROTOCOL", "EMPTY", "SCHEMA",
            "TOOBIG", "CONSTRAINT", "MISMATCH", "MISUSE", "NOLFS", "AUTH", "FORMAT", "RANGE", "NOTADB"};

    /** sqlite3.h's name of a result code: an extended one's own where apps meet it, else its primary's. */
    private static String codeName(int rc) {
        switch (rc) {
            case 261:  return "SQLITE_BUSY_RECOVERY";
            case 517:  return "SQLITE_BUSY_SNAPSHOT";
            case 262:  return "SQLITE_LOCKED_SHAREDCACHE";
            case 275:  return "SQLITE_CONSTRAINT_CHECK";
            case 531:  return "SQLITE_CONSTRAINT_COMMITHOOK";
            case 787:  return "SQLITE_CONSTRAINT_FOREIGNKEY";
            case 1043: return "SQLITE_CONSTRAINT_FUNCTION";
            case 1299: return "SQLITE_CONSTRAINT_NOTNULL";
            case 1555: return "SQLITE_CONSTRAINT_PRIMARYKEY";
            case 1811: return "SQLITE_CONSTRAINT_TRIGGER";
            case 2067: return "SQLITE_CONSTRAINT_UNIQUE";
            case 2323: return "SQLITE_CONSTRAINT_VTAB";
            case 2579: return "SQLITE_CONSTRAINT_ROWID";
            case 1032: return "SQLITE_READONLY_DBMOVED";
            default:
                int primary = rc & 0xFF;
                return primary < CODES.length ? "SQLITE_" + CODES[primary] : "SQLITE_UNKNOWN";
        }
    }
}
