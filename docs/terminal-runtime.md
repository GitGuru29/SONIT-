# SONIT Terminal Runtime

This specification defines the Linux full-screen client. Phase 1 must run with a deterministic playback fixture and the ANSI backend alone. Phase 2 adds Kitty artwork and the command palette. Both phases consume the same application snapshots and dispatch the same semantic commands.

## Session lifecycle

1. Check that input and output refer to an interactive terminal and that the output supports cursor addressing. On failure, exit with a plain diagnostic before emitting screen controls.
2. Capture termios and file status flags. Install a session guard before the first mutation. Enter raw mode, enter the alternate screen, hide the cursor, and enable negotiated input modes. Record each successful change for cleanup. Interpret raw Ctrl+C as a quit request.
3. Read the initial dimensions with TIOCGWINSZ. Present the first frame immediately, including a fallback cover while graphics capability is unknown.
4. Wait for terminal input, a signal or worker wakeup, pending writable output, or the next deadline. Drain events in order and schedule one frame from the latest immutable snapshot. The default upper bound is 30 frames per second. A settled paused screen has no frame timer.
5. On exit, EOF, a handled termination signal, or an exception, release artwork owned by the session, disable enabled input modes, reset styling, show the cursor, leave the alternate screen, and restore saved flags and termios. Attempt each cleanup independently if output has failed. Release the terminal before printing diagnostics.

On Linux, block the handled signals and read them through signalfd in the event loop. The loop owns terminal I/O and cleanup. Before a handled job-control suspension, release the terminal and then stop. On resume, reacquire it, start a new graphics session, read dimensions again and invalidate the frame. SIGKILL and loss of the terminal can prevent cleanup.

## Frame and scene contract

The UI thread owns the scene, the input focus and the sole terminal writer. Workers send typed events through the application queue. Only the reducer publishes playback status. For example, Space dispatches TogglePlayback and the next engine confirmation changes the displayed status. Navigation can update the presentation snapshot immediately.

| Stage | Input | Output |
| --- | --- | --- |
| Components | Immutable domain and UI snapshots, semantic theme roles | Retained nodes with stable IDs, content, state dependencies and actions |
| Layout | Nodes, viewport, active overlay | Positioned text runs, fills, artwork rectangles and hit regions in paint order |
| Compositor | Clipped scene, previous committed frame | Desired cell grid, desired image placements and ordered output operations |
| Terminal writer | Operations and a byte offset | Partial or complete write, or a session error |

Coordinates are zero-based, measured in terminal cells, with half-open rectangles. Intersect child bounds with the parent clip and viewport. Use the same final rectangles for painting and hit testing. Convert to one-based coordinates only at the ANSI and mouse protocol boundaries. The theme assigns gold to focus and playback, muted text to secondary metadata, and a visible selection marker for terminals with limited colour.

Each cell holds a style and either a grapheme cluster, a continuation marker, or a blank. Segment sanitized UTF-8 before measuring. Use a shared width policy for layout, clipping, cursor movement and editing. Treat ambiguous-width characters as narrow by default. The C++ layout library uses ICU character boundaries. It assigns two columns to wide and fullwidth glyphs and emoji presentation clusters, including flags and joined emoji. Store the cluster in its leading cell and reserve the next cell for continuation. Replace invalid bytes and control characters with printable replacements. Attach combining marks to their base and use a visible base for isolated marks. Clip a wide cluster as a unit. Overwriting either half invalidates its entire old footprint.

Keep the last fully emitted grid. Compare dirty rows, extend differences over complete clusters, and emit cursor-addressed runs of changed cells and styles. Paint blanks where text shrinks. Use explicit positioning across row boundaries to avoid accidental scrolling. An identical scene emits zero bytes. A timeline tick can dirty the timeline alone. On a short write retain the unsent suffix and finish it before starting another frame. Publish the new hit map after the frame commits. Coalesce newer snapshots while output is pending.

## Input and focus

An incremental byte parser retains partial UTF-8, CSI and APC sequences across reads. Decode key presses, SGR mouse events, focus reports and protocol replies into distinct event types. A short monotonic deadline resolves standalone Escape. Bound sequence lengths and discard malformed control sequences through their terminator. Consume late graphics replies even after a probe has expired.

Route input first to session controls, then the top modal overlay, the focused region, and finally global shortcuts. Printable input in search and palette fields edits the query. Escape dismisses the overlay and restores its invoking focus. Up and Down move queue selection, Enter activates the selected queue entry, and Left and Right seek on the timeline. Queue entries carry stable entry IDs so a duplicate track can be selected independently. Revalidate the entry ID at dispatch if the queue changed.

With mouse reporting enabled, map presses and wheel events through the committed hit map, inspecting the topmost eligible region first. Modal overlays capture clicks within the viewport. Register timeline and queue hit regions with the same actions used by keyboard controls. During resize, ignore pointer activations until the replacement layout commits. Preserve keyboard input throughout.

## Graphics lifecycle

Probe asynchronously with a small direct RGB query using a session-owned image ID. Enable uploads only upon a matching successful reply. An error or deadline expiry selects the ANSI cover for this session. In plain terminal mode skip probing. Render metadata and controls during probing, upload and fallback.

An artwork worker decodes and prepares bounded PNG data and computes its content hash. Its completion carries the request generation so an old download cannot replace the active track's cover. Maintain separate tables for content hash to terminal image ID and scene node to placement ID and rectangle. Scope terminal IDs to the current session.

Transmit with Kitty action t and format 100. Split base64 into chunks up to 4096 bytes, using multiples of four for intermediate chunks. Set m=1 until the final m=0. Serialize consecutive chunks of a transfer and resume partial writes by byte offset. After acknowledgement, place the image using action p at the reserved rectangle with explicit cell dimensions and cursor movement disabled. Reuse uploaded content across tracks. Remove a placement when hidden or moved, then place again if visible. Evict unplaced images under a bounded byte budget. On a missing-image reply invalidate the cache entry and retry once before falling back. [Kitty graphics protocol](https://sw.kovidgoyal.net/kitty/graphics-protocol/)

## Resize and recovery

Coalesce SIGWINCH notifications, read the latest dimensions and rebuild layout from the current snapshot. For zero dimensions defer painting until a valid size arrives. Reserve space for playback status and transport first, then metadata, artwork and the queue. In compact mode keep the queue reachable through Q. At tiny sizes clip to the viewport and retain the quit shortcut. Invalidate cell history on resize, reposition visible cached images and repaint once. Focus regain requests a refresh. Resize and focus events preserve playback and the selected queue entry.

## Acceptance fixtures

| Scenario | Observable result |
| --- | --- |
| Render the same snapshot twice, then advance elapsed time | The second frame emits nothing. The third changes only timeline cells. |
| Replace a double-width title with a shorter title containing combining marks | Old trailing cells clear. No orphan continuation or split cluster appears. |
| Split an arrow, UTF-8 key, mouse report and probe reply at every byte boundary | Every split produces the same semantic events as a single read. |
| Navigate duplicate queue entries with keys and mouse | Both routes activate the intended entry ID. A modal overlay captures clicks. |
| Resize repeatedly during a short write | Output completes in order. The final grid and hit map match the latest dimensions. |
| Show two tracks with identical artwork, cover the panel, then resize | One upload serves both tracks. Hidden placements disappear and resized placements reuse the image. |
| Delay, reject or omit the probe response | Playback controls remain usable. Subsequent frames show the ANSI cover without image uploads. |
| Enter and exit under a pseudo-terminal, inject setup failure, suspend/resume, send SIGTERM | Compare termios and flags with the original values and check cleanup for every enabled mode. |

Use a fake clock, scripted input bytes, immutable snapshots and a writer with configurable short writes for deterministic renderer and parser tests. Use a pseudo-terminal for session restoration and resize tests. These fixtures require neither a running provider nor an audio device.

### Running the Phase 1 fixture

Launch `./build/sonit --demo` in a terminal. The fixture starts paused at 0:00 of a 4:38 track. Space or a left click on the transport toggles its clock. Resize the terminal during playback to move the transport and its hit region together. Ctrl+C exits. The fixture runs entirely in memory.

Run `ctest --test-dir build --output-on-failure` after building. The deterministic clock test checks pause, resume, replay and the exact ANSI update at a one-second boundary. The pseudo-terminal test drives the executable through startup, keyboard playback, resize, mouse pause and terminal restoration.

### Graphics capability and cover fallback

The session sends a one-pixel direct RGB query and waits up to 300 ms through the input event loop. Only a matching OK reply enables graphics for that session. Errors and expired queries select ANSI output. Resuming from suspension starts a new query with a fresh ID. Pass `--plain` to skip graphics probing. [Kitty graphics protocol](https://sw.kovidgoyal.net/kitty/graphics-protocol/)

In the demo, viewports of at least 58 columns and 9 rows show a Unicode record in the artwork area while cover pixels are unavailable. Smaller viewports give the space back to metadata and playback controls.

### Demo cover placement

The executable embeds the original 400 × 400 PNG for *Midnight Architecture*. Its SHA-256 identifies the single cover held by the demo session. When the panel fits and Kitty acknowledges the probe, SONIT uploads the PNG in base64 chunks. The Unicode record stays visible until the upload succeeds. Resizing deletes the old placement, repaints the text and places the same image ID in the new rectangle. Shrinking the window below the artwork breakpoint hides the placement and retains the image for the next expansion. A missing-image reply triggers one fresh upload. Exit and suspension release the terminal image.

### Command palette and keyboard help

Press `/` to open the palette or `?` for help. Type part of a command name, use Up and Down to select it, and press Enter or click its row to run it. The palette ranks recently used commands first. Playback actions follow the current demo state. Escape returns to the player. Choosing Quit from the palette opens a confirmation.
