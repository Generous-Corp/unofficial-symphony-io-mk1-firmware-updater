/* C interface of the engine for the app (app/Sources/Engine/EngineBackend.swift).
 *
 * A thin layer over engine.hpp: it creates the transport, keeps one log per
 * session, runs one flow per call and returns its result as JSON. It makes no
 * decision of its own and sends nothing itself; every request still goes
 * through Engine and its Guard. Nothing here throws: a C++ exception is turned
 * into a result with "ok": false.
 *
 * Calls block until the flow has ended (a flow can take minutes). The app
 * calls them on one serial background queue, never two at a time on one
 * session. Callbacks run on the calling thread.
 *
 * Two builds:
 *   app (release and demo):  real transport (IOKit), no simulator.
 *   app tests:               -DSYMFW_FACADE_SIM, the stage-1 simulator, and
 *                            engine/real_transport_absent.cpp (no IOKit).
 */
#ifndef SYMFW_APP_FACADE_H
#define SYMFW_APP_FACADE_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct symfw_session symfw_session;

typedef struct symfw_callbacks {
  void *ctx;
  /* Every complete line of the log, as written to the file. */
  void (*log_line)(void *ctx, const char *line);
  /* One JSON object per event: {"event":"status"|"tell"|"section-write"|"section-done"|"write-window", ...}. */
  void (*event)(void *ctx, const char *json);
  /* A data block of a download was acknowledged. */
  void (*download_progress)(void *ctx, unsigned block, unsigned blocks);
  /* SPEC D17. on = 1 before a flow sends its first request, 0 when it has ended.
   * Returns 0 when the Mac is kept awake (or released); otherwise non-zero and
   * writes the reason into `reason` (at most `size` bytes, NUL-terminated). */
  int (*keep_awake)(void *ctx, int on, char *reason, unsigned size);
} symfw_callbacks;

/* Options of one write. Both must be 1 for symfw_update to write anything. */
typedef struct symfw_update_flags {
  int confirm_update;        /* the user pressed Update, or confirmed Force Updates */
  int accept_one_way_write;  /* the user accepted that a module write cannot be undone */
} symfw_update_flags;

/* The tool version of the engine ("symfw 0.1.0"). */
const char *symfw_engine_version(void);

/* 1 when this build can reach a real unit (the real transport is linked). */
int symfw_real_transport_linked(void);

/* A session on the real transport. NULL when the real transport is not linked.
 * images_dir: the folder with the 19 images and UpdateVersionsList.plist.
 * log_path:   the log file of this session (created, truncated). */
symfw_session *symfw_session_new_real(const char *images_dir, const char *log_path, symfw_callbacks callbacks,
                                      char **error);

#ifdef SYMFW_FACADE_SIM
/* A session on a simulated unit described by `sim_config` (the text format of
 * engine/sim_transport.hpp). The simulated unit keeps its state across calls. */
symfw_session *symfw_session_new_sim(const char *sim_config, const char *images_dir, const char *log_path,
                                     symfw_callbacks callbacks, char **error);
/* The simulated unit's state (describeSimUnit), after letting a restart that is under way finish. */
char *symfw_sim_report(symfw_session *session);
/* Adds a fault rule (the value of a "fault =" line of the sim config) to the
 * simulated unit, for the flows that follow. Returns 0 on success. */
int symfw_sim_add_fault(symfw_session *session, const char *rule);
#endif

void symfw_session_free(symfw_session *session);

/* Path of the session's log file (owned by the session). */
const char *symfw_session_log_path(symfw_session *session);

/* An "N" line from the app in the session log ("app: <text>"), e.g. the agreement to the Terms
 * of Use or what happened to the Maestro USB helper. Sent to the log_line callback too unless
 * echo is 0 (a line the app has already shown). Touches no unit. Call it on the thread that
 * runs the flows. */
void symfw_session_note(symfw_session *session, const char *text, int echo);

/* Flows. Each returns a JSON object (free it with symfw_string_free):
 *   {"ok":bool, "flow":..., "summary":..., "stop":{"where","what","condition","next"},
 *    "devices":[...], "holders":[...], "findings":[...], "before":{reads}, "after":{reads},
 *    "decision":{...}, "afterDecision":{...}, "sections":[...], "fullyVerified":bool}
 * location: the unit's USB location ID, 0 for "the only unit attached". */
char *symfw_observe(symfw_session *session);
char *symfw_plan(symfw_session *session, unsigned location, int force);
char *symfw_update(symfw_session *session, unsigned location, int force, symfw_update_flags flags);

/* Checks all 19 images and UpdateVersionsList.plist in `images_dir` against
 * the table of SPEC section C. Returns NULL when all pass, otherwise one line
 * per failure (free with symfw_string_free). */
char *symfw_verify_images(const char *images_dir);

void symfw_string_free(char *text);

#ifdef __cplusplus
}
#endif

#endif /* SYMFW_APP_FACADE_H */
