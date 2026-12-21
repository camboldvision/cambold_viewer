/* SPDX-License-Identifier: Apache-2.0 */
const tr = window.CamBoldI18n.t;
import { logMessage } from "./messages.js";
const $ = (id) => document.getElementById(id);
const embeddedSdk = window.parent !== window;
// WebView2 injects the native binding into child frames too, but its replies
// are delivered to the top-level frame. Embedded views must use that frame's
// binding so requests and Promise resolutions share the same context.
const nativeViewer = () =>
    embeddedSdk
        ? typeof window.parent.viewer === "function"
            ? window.parent.viewer
            : null
        : typeof window.viewer === "function"
          ? window.viewer
          : null;
if (embeddedSdk) {
    document.body.classList.add("embedded");
    for (const id of ["port", "scan", "connect", "disconnect"])
        $(id).hidden = true;
}
let lastData = null,
    rendering = null,
    busy = false,
    generation = null,
    lastBoundary = null,
    subscriptionSession = null;
const gyroSamples = [],
    accelSamples = [];
let localError = "",
    boardError = "";
function showError() {
    const text = boardError || localError;
    $("error").hidden = !text;
    $("error").textContent = tr(text);
}
function error(text) {
    localError = String(text ?? "");
    showError();
}
function mapError(text) {
    const detail = String(text ?? "").trim();
    const labels = {
        MAP_FEATURE_VERSION_MISMATCH:
            "Check the HFNet setting and map version. Use the same feature mode as the saved map.",
        MAP_NO_FEATURES:
            "The selected map has no local features. Create a new map before resuming mapping or localization.",
        CAMERA_BUSY:
            "Another on-board algorithm is using the camera. Stop it before starting CamBold SLAM.",
        CAMERA_CONTROL_UNAVAILABLE:
            "Automatic camera setup is unavailable. Check that the matching stereo-imu-capture service is running.",
        MAP_PROJECTION_MISMATCH:
            "This map's camera geometry is unsupported. Select a compatible map or create a new one.",
        MAP_NOT_FOUND: "The selected map does not exist. Refresh the map list.",
        MAP_EMPTY: "The selected map has no valid nodes. Create a new map.",
        MAP_SAVE_FAILED: "Could not save the map. Check device storage and try again.",
        MAP_INVALID: "The selected map is invalid. Check the file or create a new map.",
        MAP_BUSY: "The map database is still open. Wait for the current write to finish.",
        INVALID_MAP_NAME: "Invalid map name. Check length, surrounding spaces and reserved characters.",
    };
    const hint = detail.includes("this map uses FAST/ORB")
        ? "This map uses FAST/ORB. Turn off HFNet to open it."
        : detail.includes("this map uses HFNet")
          ? "This map uses HFNet. Turn on HFNet to open it."
          : labels[detail.split(":", 1)[0]];
    return hint ? `${tr(hint)} · ${detail}` : detail;
}
function boardStatus(state) {
    boardError = "";
    if (state.connection === "READY" && state.last_error &&
        (state.error_code !== "MODEL_MISSING" || $("use-hfnet").checked)) {
        boardError = `${tr("Device error")} · ${mapError(state.last_error)}`;
        if (state.calibration_ready === false)
            boardError = `${tr(boardError)} ${tr("Write a valid calibration file; the device will retry automatically.")}`;
    }
    showError();
}
async function api(action, values = {}) {
    if (!nativeViewer())
        throw new Error("The native connection is not ready. Open this page in CamBold Viewer.");
    const response = JSON.parse(await nativeViewer()({ action, ...values }));
    if (!response.ok) throw new Error(response.error || "Request failed");
    return response;
}
function action(id, fn) {
    $(id).addEventListener("click", async () => {
        try {
            error("");
            await fn();
        } catch (e) {
            error(e.message);
        }
    });
}
async function scanPorts() {
    const result = await api("ports"),
        select = $("port"),
        previous = select.value;
    const automatic = document.createElement("option");
    automatic.value = "";
    automatic.textContent = tr("Auto-detect SDK device");
    select.replaceChildren(
        automatic,
        ...result.ports.map((port) => {
            const option = document.createElement("option");
            option.value = option.textContent = port;
            return option;
        }),
    );
    select.value = result.ports.includes(previous) ? previous : "";
}
action("scan", scanPorts);
action("connect", () => api("connect", { port: $("port").value.trim() }));
action("disconnect", () => api("disconnect"));
let mapEntries = [],
    mapOptionKey = "",
    mapDefaultsSession = null,
    mapConfirmationPending = false,
    newMapRun = null,
    commandRequest = null,
    lastOperation = "",
    modeRequest = null,
    processingRequest = null,
    elevatorRequest = null;
const runningStates = new Set([
    "CONFIGURING_CAMERA",
    "STARTING",
    "INITIALIZING",
    "RUNNING",
    "STOPPING",
]);
function mapSelection() {
    const mode = $("map-mode").value;
    const name =
        mode === "new" ? $("map-name").value.trim() : $("map-select").value;
    if (!name)
        throw new Error(mode === "new" ? "Enter a map name" : "Select a saved map");
    if (
        new TextEncoder().encode(name).length > 80 ||
        /^[. ]|[. ]$|[\x00-\x1f\x7f/\\:*?"<>|]/.test(name)
    )
        throw new Error(
            "Map names are limited to 80 bytes and cannot contain path separators, reserved characters, or leading/trailing spaces or periods",
        );
    return {
        map_name: name,
        map_mode: mode,
        use_hfnet: $("use-hfnet").checked,
        backend_enabled: $("backend-enabled").checked,
        dense_reconstruction: $("dense-reconstruction").checked,
    };
}
function renderMapOptions(state = lastData?.state || {}) {
    const mode = $("map-mode").value,
        activeName = runningStates.has(state.state) ? state.map_name : "",
        key = JSON.stringify([mode, mapEntries, activeName]);
    if (key !== mapOptionKey) {
        mapOptionKey = key;
        const select = $("map-select"),
            previous = select.value;
        const options = mapEntries.map((entry) => {
            const option = document.createElement("option");
            option.value = entry.name;
            option.textContent = entry.name;
            option.translate = false;
            option.title = `${entry.name} · ${(entry.bytes / 1048576).toFixed(2)} MiB`;
            return option;
        });
        if (activeName && !mapEntries.some((e) => e.name === activeName)) {
            const option = document.createElement("option");
            option.value = option.textContent = activeName;
            option.translate = false;
            options.unshift(option);
        }
        if (!activeName && (mode === "new" || !options.length)) {
            const option = document.createElement("option");
            option.value = "";
            option.textContent = tr(mode === "new" ? "New map…" : "No saved maps");
            options.unshift(option);
        }
        select.replaceChildren(...options);
        const preferred = mapEntries.some((e) => e.name === previous)
            ? previous
            : mapEntries.some((e) => e.name === state.map_name)
              ? state.map_name
              : mode === "new"
                ? ""
                : mapEntries[0]?.name || "";
        select.value = activeName || preferred;
    }
    $("map-name-row").hidden = mode !== "new";
}
$("map-mode").addEventListener("change", async () => {
    const state = lastData?.state || {};
    if (runningStates.has(state.state)) {
        const mode = $("map-mode").value;
        if (mode === "new" || modeRequest || $("map-mode").disabled) return;
        const request = modeRequest = { mode, session: state.session_id, run: state.run_id };
        applyMapControls(lastData);
        try {
            error("");
            await api("command", { command: "SET_MAP_MODE", args: { map_mode: mode } });
        } catch (e) {
            if (modeRequest === request) {
                modeRequest = null;
                error(e.message);
                applyMapControls(lastData);
            }
        }
        return;
    }
    applyMapControls(lastData || {});
});
$("map-select").addEventListener("change", () => {
    if ($("map-mode").value === "new")
        $("map-name").value = $("map-select").value;
    applyMapControls(lastData || {});
});
$("map-name").addEventListener("input", () => applyMapControls(lastData || {}));
function mapExists(name) {
    return mapEntries.some((entry) => entry.name === name);
}
async function changeProcessing() {
    if (mapConfirmationPending || processingRequest) return;
    if (!$("backend-enabled").checked) $("dense-reconstruction").checked = false;
    const args = {
        backend_enabled: $("backend-enabled").checked,
        dense_reconstruction: $("dense-reconstruction").checked,
    };
    try {
        error("");
        const run = newMapRun;
        if (args.backend_enabled && run && !run.backendStarted && mapExists(run.name)) {
            if (!(await confirmMapRebuild(run.name))) return;
            // Polling continues while the dialog is open.
            if (run !== newMapRun || run.backendStarted || $("backend-enabled").disabled) return;
        }
        processingRequest = { ...args, session: lastData?.state?.session_id };
        applyMapControls(lastData || {});
        await api("command", { command: "SET_PROCESSING", args });
    } catch (e) {
        processingRequest = null;
        error(e.message);
        applyMapControls(lastData || {});
    }
}
$("backend-enabled").addEventListener("change", changeProcessing);
$("dense-reconstruction").addEventListener("change", changeProcessing);
$("use-hfnet").addEventListener("change", () => {
    boardStatus(lastData?.state || {});
    applyMapControls(lastData || {});
});
$("elevator-enabled").addEventListener("change", async () => {
    const enabled = $("elevator-enabled").checked;
    elevatorRequest = { enabled, session: lastData?.state?.session_id };
    applyMapControls(lastData || {});
    try {
        error("");
        await api("command", { command: "SET_ELEVATOR", args: { enabled } });
    } catch (e) {
        elevatorRequest = null;
        error(e.message);
        applyMapControls(lastData || {});
    }
});
action("refresh-maps", () => api("maps"));
async function confirmMapRebuild(name) {
    const dialog = $("map-confirm-dialog");
    $("map-confirm-message").textContent = tr(`Rebuild the map “${name}”?`);
    dialog.returnValue = "cancel";
    mapConfirmationPending = true;
    applyMapControls(lastData || {});
    try {
        return await new Promise((resolve, reject) => {
            const onClose = () => resolve(dialog.returnValue === "confirm");
            dialog.addEventListener("close", onClose, { once: true });
            try {
                dialog.showModal();
            } catch (e) {
                dialog.removeEventListener("close", onClose);
                reject(e);
            }
        });
    } finally {
        mapConfirmationPending = false;
        applyMapControls(lastData || {});
        if (!$("start").disabled) $("start").focus();
    }
}
document.querySelectorAll("[data-command]").forEach((button) =>
    button.addEventListener("click", async () => {
        if (mapConfirmationPending || commandRequest || button.disabled) return;
        let request = null;
        try {
            error("");
            const command = button.dataset.command;
            const args = command === "START" ? mapSelection() : {};
            const session = lastData?.state?.session_id;
            if (
                command === "START" &&
                args.backend_enabled &&
                args.map_mode === "new" &&
                mapExists(args.map_name) &&
                !(await confirmMapRebuild(args.map_name))
            )
                return;
            // The connection or algorithm state may change while the dialog is open.
            if (button.disabled || session !== lastData?.state?.session_id) return;
            request = commandRequest = {
                command, session, run: lastData.state.run_id,
                saves: lastData.state.map_save_count || 0,
            };
            applyMapControls(lastData || {});
            await api("command", { command, args });
        } catch (e) {
            if (commandRequest === request) commandRequest = null;
            error(e.message);
            applyMapControls(lastData || {});
        }
    }),
);
function mapSaveStatus(state, active, saving, runtimeSave) {
    if (saving) return "Saving…";
    if (active && state.map_save_count)
        return state.map_pending_save
            ? `Saved × ${state.map_save_count} · New changes`
            : `Saved × ${state.map_save_count}`;
    if (state.map_saved) return "Saved";
    if (state.map_read_only && !state.map_pending_save) return "Original map is read-only";
    if (!active) return "—";
    if (state.map_mode === "resume" && !state.map_aligned) return "Waiting for relocalization";
    if (!runtimeSave) return "Saved when stopped";
    if (state.map_pending_save) return "Unsaved changes";
    return state.backend_enabled === false ? "Backend paused" : "Waiting for keyframe";
}
function applyMapControls(data) {
    const state = data.state || {},
        ready = state.connection === "READY";
    const active = runningStates.has(state.state);
    // A new-map run can start in VIO-only mode. Remember actual backend use,
    // not a checkbox click that could be cancelled or rejected by the device.
    if (!ready || !active || state.map_mode !== "new") {
        newMapRun = null;
    } else {
        if (!newMapRun || newMapRun.session !== state.session_id ||
            newMapRun.run !== state.run_id || newMapRun.name !== state.map_name) {
            newMapRun = {
                session: state.session_id, run: state.run_id, name: state.map_name,
                backendStarted: false,
            };
        }
        if (state.backend_enabled || state.map_pending_save || state.map_save_count)
            newMapRun.backendStarted = true;
    }
    if (commandRequest &&
        (!ready || commandRequest.session !== state.session_id ||
         (commandRequest.command === "START" && active) ||
         (commandRequest.command !== "START" && (!active || state.state === "STOPPING")) ||
         (commandRequest.command === "SAVE_MAP" &&
             (commandRequest.run !== state.run_id || state.map_save_count > commandRequest.saves))))
        commandRequest = null;
    const operation = state.last_result,
        operationKey = operation?.operation_id || JSON.stringify(operation);
    if ((operation?.status === "failed" || operation?.code) &&
        operationKey !== lastOperation) {
        lastOperation = operationKey;
        modeRequest = null;
        processingRequest = null;
        elevatorRequest = null;
        commandRequest = null;
        error(mapError(operation.message || "Device operation failed"));
    }
    const supported =
        Array.isArray(state.capabilities) &&
        state.capabilities.includes("map_management");
    const runtimeSave = state.capabilities?.includes("runtime_map_save");
    const saving = commandRequest?.command === "SAVE_MAP" || state.map_saving;
    const pending = mapConfirmationPending || !!commandRequest || saving;
    const runtimeProcessing = state.capabilities?.includes("runtime_processing");
    const runtimeMode = state.capabilities?.includes("runtime_map_mode");
    if (modeRequest && (!ready || !active || modeRequest.session !== state.session_id ||
        modeRequest.run !== state.run_id ||
        (!state.map_mode_pending && state.map_mode === modeRequest.mode)))
        modeRequest = null;
    const switching = !!modeRequest || state.map_mode_pending;
    if (processingRequest &&
        (!ready || processingRequest.session !== state.session_id ||
         (!state.processing_options_pending &&
          state.backend_enabled === processingRequest.backend_enabled &&
          state.dense_reconstruction === processingRequest.dense_reconstruction)))
        processingRequest = null;
    if (elevatorRequest &&
        (!ready || elevatorRequest.session !== state.session_id ||
         (!state.elevator_options_pending &&
          state.elevator_enabled === elevatorRequest.enabled)))
        elevatorRequest = null;
    const defaults = data.descriptors?.map_options;
    if (ready && defaults && mapDefaultsSession !== state.session_id) {
        mapDefaultsSession = state.session_id;
        $("map-mode").value = state.map_mode || defaults.default_mode || "new";
        $("map-name").value = state.map_name || defaults.default_map || "";
        mapOptionKey = "";
    }
    mapEntries = data.map_catalog?.maps || [];
    if (active && state.map_mode) {
        $("map-mode").value = modeRequest?.mode || state.map_mode;
        $("map-name").value = state.map_name || "";
    }
    $("map-mode").querySelector('[value="new"]').disabled = active;
    const canSelectFeatures = state.capabilities?.includes("start_fast_orb");
    if (active && typeof state.use_hfnet === "boolean")
        $("use-hfnet").checked = state.use_hfnet;
    else if (ready && !canSelectFeatures)
        $("use-hfnet").checked = true;
    $("use-hfnet").disabled = !ready || !canSelectFeatures || active || pending;
    renderMapOptions(state);
    for (const id of ["map-select", "map-name"])
        $(id).disabled = !ready || !supported || active || pending;
    const processing = processingRequest || state;
    $("backend-enabled").checked = processing.backend_enabled !== false;
    $("dense-reconstruction").checked =
        $("backend-enabled").checked && processing.dense_reconstruction === true;
    const poseOnly = $("map-mode").value === "new" && !$("backend-enabled").checked &&
        !newMapRun?.backendStarted;
    const checkingNames = $("map-mode").value === "new" && data.map_catalog?.loading;
    const changing = !!processingRequest || state.processing_options_pending;
    const canChangeMode = state.state === "RUNNING" || state.state === "INITIALIZING";
    $("map-mode").disabled = !ready || !supported || pending || switching || changing ||
        (active && (!runtimeMode || !canChangeMode || (state.map_mode === "new" && !state.map_nodes)));
    const canChange = ready && runtimeProcessing && !pending && !changing && !switching &&
        (!active || canChangeMode);
    $("backend-enabled").disabled = !canChange || (active && poseOnly && checkingNames);
    $("dense-reconstruction").disabled = !canChange || !$("backend-enabled").checked;
    if (!elevatorRequest)
        $("elevator-enabled").checked = state.elevator_enabled === true;
    const elevatorChanging = !!elevatorRequest || state.elevator_options_pending;
    $("elevator-enabled").disabled = !ready ||
        !state.capabilities?.includes("runtime_elevator") || pending ||
        elevatorChanging || state.state === "STOPPING";
    $("elevator-hint").textContent = tr(elevatorChanging
        ? "Changing elevator estimation…"
        : $("elevator-enabled").checked
          ? "Estimates vertical elevator motion automatically; can be disabled while running."
          : "Disabled by default; can be enabled while running.");
    $("reconstruction-hint").textContent = tr(changing
        ? "Changing processing mode…"
        : !$("backend-enabled").checked
          ? "Pose estimation only. Backend and map updates are paused and resume when enabled."
          : $("dense-reconstruction").checked
        ? "Creates a colored dense map. SDK IMU upload is paused while the camera continues to use IMU for tracking."
        : "Creates a sparse map for mapping and relocalization. Depth preview can be enabled separately.");
    $("refresh-maps").disabled = !ready || !supported || mapConfirmationPending;
    let valid = false;
    try {
        mapSelection();
        valid = true;
    } catch (_) {}
    $("start").disabled =
        !ready ||
        !supported ||
        active ||
        pending ||
        changing ||
        elevatorChanging ||
        (checkingNames && $("backend-enabled").checked) ||
        !valid ||
        state.calibration_ready === false ||
        ($("use-hfnet").checked && state.model_ready === false);
    $("start").hidden = active && !!runtimeSave;
    $("save-map").hidden = !$("start").hidden;
    $("save-map").disabled = !ready || !runtimeSave || !canChangeMode ||
        pending || changing || switching || elevatorChanging ||
        !state.map_nodes || !state.map_pending_save;
    $("save-map").textContent = tr(saving ? "Saving…" : "Save map");
    $("stop").disabled =
        !ready || !active || pending || changing || switching || state.state === "STOPPING";
    $("stop").textContent = tr(poseOnly ? "Stop" :
        state.map_mode === "localization" && !state.map_pending_save ? "Stop localization" : "Stop and save");
    $("active-map").textContent = state.map_name || "—";
    $("active-map").title = state.map_name || "";
    $("localization-state").textContent =
        tr({
            MAPPING: "Mapping",
            SEARCHING: "Waiting for relocalization",
            LOCALIZED: "Localized",
            ODOMETRY: "Odometry",
            DISABLED: "Backend paused",
        }[state.map_localization] || "—");
    $("map-save-state").textContent = tr(mapSaveStatus(state, active, saving, runtimeSave));
    const hints = {
        new: "Enter a new name to create a map. Rebuilding an existing name backs up the original. Saves when stopped.",
        resume: "Loads the selected map and resumes mapping after relocalization. Saves updates when stopped.",
        localization:
            "Localizes in the selected map without modifying it. Poses use map coordinates after a known scene is recognized.",
    };
    $("map-hint").textContent =
        tr(ready && !supported
            ? "Map management is unavailable in this firmware. Update the device software."
            : switching
              ? "Changing map mode…"
            : checkingNames
              ? "Reading maps from the camera…"
            : poseOnly
              ? "No map will be saved. If the name is in use, you will be asked before enabling the backend."
            : active && runtimeMode
              ? state.map_mode === "localization"
                ? state.map_pending_save
                  ? "Map frozen. Stopping keeps earlier mapping changes."
                  : "Map frozen. Choose Resume mapping to update this map in place."
                : state.map_mode === "new" && !state.map_nodes
                  ? "Mode switching is available after the first keyframe."
                  : "Choose Localization only to freeze this map and keep tracking."
            : data.map_catalog?.loading
              ? "Reading maps from the camera…"
              : hints[$("map-mode").value]);
}
function clearPreview(message = "Left image subscription is disabled") {
    const img = $("image0");
    img.removeAttribute("src");
    img.dataset.frame = "";
    img.dataset.stamp = "";
    img.removeAttribute("width");
    img.removeAttribute("height");
    img.style.width = "";
    img.style.height = "";
    img.style.transform = "";
    img.parentElement.style.aspectRatio = "";
    $("image-meta0").textContent = tr(message);
}
function subscribe() {
    return api("subscribe", {
        images: $("images").checked,
        dense: $("dense").checked,
    });
}
$("images").addEventListener("change", () => {
    if (!$("images").checked) clearPreview();
    if (lastData?.state?.connection === "READY")
        subscribe().catch((e) => error(e.message));
});
$("dense").addEventListener("change", () => {
    if (lastData?.state?.connection === "READY")
        subscribe().catch((e) => error(e.message));
});
action("clear", () => api("clear"));
action("home", () => rendering?.home(false));
action("top", () => rendering?.home(true));
action("enable-imu", () => api("enable_imu"));
const fixed = (v, n = 3) =>
    Number.isFinite(Number(v)) ? Number(v).toFixed(n) : "—";
const timingRows = [
    ["processing_ms", "Pose processing"],
    ["mapping_ms", "Map processing (last 10 frames)"],
];
const timingCells = new Map();
for (const [key, label] of timingRows) {
    const row = document.createElement("tr");
    const name = document.createElement("th");
    name.textContent = tr(label);
    const cell = document.createElement("td");
    cell.textContent = tr("—");
    row.append(name, cell);
    $("timing-stages").appendChild(row);
    timingCells.set(key, cell);
}
function applyTiming(state) {
    $("timing-window").textContent =
        tr(state.state === "RUNNING" ? "Device processing time" : "Waiting to run");
    for (const [key, cell] of timingCells)
        cell.textContent = tr(state[key] == null ? "—" : fixed(state[key], 2));
}
function plot(id, samples) {
    const canvas = $(id),
        rect = canvas.getBoundingClientRect(),
        ratio = Math.min(window.devicePixelRatio || 1, 2);
    const width = Math.max(1, Math.floor(rect.width * ratio)),
        height = Math.max(1, Math.floor(rect.height * ratio));
    if (canvas.width !== width || canvas.height !== height) {
        canvas.width = width;
        canvas.height = height;
    }
    const c = canvas.getContext("2d");
    c.clearRect(0, 0, width, height);
    c.strokeStyle = "#29374a";
    c.lineWidth = ratio;
    c.beginPath();
    c.moveTo(0, height / 2);
    c.lineTo(width, height / 2);
    c.stroke();
    let bound = 1;
    for (const sample of samples)
        for (const value of sample) bound = Math.max(bound, Math.abs(value));
    ["#59cbdc", "#f3b65c", "#bf9cff"].forEach((color, axis) => {
        c.strokeStyle = color;
        c.beginPath();
        samples.forEach((sample, i) => {
            const x = (width * i) / Math.max(1, samples.length - 1),
                y = height / 2 - (sample[axis] / bound) * height * 0.43;
            i ? c.lineTo(x, y) : c.moveTo(x, y);
        });
        c.stroke();
        c.fillStyle = color;
        c.font = `${10 * ratio}px sans-serif`;
        c.fillText(tr("XYZ"[axis]), (8 + axis * 22) * ratio, 12 * ratio);
    });
}
function image(camera, data) {
    if (String(camera) !== "0" || !$("images").checked) return;
    const img = $(`image${camera}`);
    // Frame metadata is authoritative, including resolution changes on reconnect.
    img.width = data.width;
    img.height = data.height;
    const descriptor = (lastData?.descriptors?.cameras || []).find(
        (entry) => Number(entry.camera_id) === Number(camera),
    );
    const rotated = Number(descriptor?.projection || 0) === 1;
    img.parentElement.style.aspectRatio = rotated
        ? `${data.height} / ${data.width}`
        : `${data.width} / ${data.height}`;
    img.style.width = `${rotated ? (data.width / data.height) * 100 : 100}%`;
    img.style.height = `${rotated ? (data.height / data.width) * 100 : 100}%`;
    img.style.transform =
        "translate(-50%, -50%)" + (rotated ? " rotate(90deg)" : "");
    img.dataset.frame = data.frame_id;
    img.dataset.stamp = data.timestamp_ns;
    if (img.src !== data.jpeg) img.src = data.jpeg;
    $(`image-meta${camera}`).textContent =
        tr(`${data.width}×${data.height} · frame ${data.frame_id} · ${data.source === 101 ? "Tracked features" : `${(data.features || []).length} features`}`);
}
function cameraConfiguration(state) {
    const camera = state.camera_configuration;
    $("camera-configuration").textContent = state.state === "CONFIGURING_CAMERA"
        ? tr("Configuring camera automatically…")
        : camera
          ? tr(`${camera.source === "map" ? "Map camera settings" : "Camera settings"}: ${camera.projection === 1 ? "Vertical cylindrical" : "Horizontal perspective"} · ${camera.width}×${camera.height} · ${camera.frame_rate} fps · Focal ${fixed(camera.focal_px, 2)} px`) +
            (camera.projection === 1 ? ` · ${tr("FOV")} ${fixed(camera.vertical_fov, 1)}°` : "") +
            (camera.adjusted ? ` ${tr("(adjusted and saved automatically)")}` : "")
          : tr("Resolution and frame rate are configured at startup. Loading a map restores its camera settings.");
}
window.addEventListener("camboldlanguagechange", () => {
    if (lastData) cameraConfiguration(lastData.state || {});
});
function apply(data) {
    lastData = data;
    const state = data.state || {};
    boardStatus(state);
    $("connection").textContent = tr(state.connection || "DISCONNECTED");
    $("connection").classList.toggle("ready", state.connection === "READY");
    $("algorithm").textContent =
        tr({ WAITING_CALIBRATION: "WAITING_CALIBRATION", CONFIGURING_CAMERA: "CONFIGURING_CAMERA" }[
            state.state
        ] ||
        state.state ||
        "IDLE");
    $("run").textContent = tr(state.run_id || "—");
    $("run").title = tr(state.run_id || "");
    $("epoch").textContent = tr(state.epoch ?? "—");
    cameraConfiguration(state);
    $("rtt").textContent =
        tr(state.rtt_ms == null ? "—" : `${fixed(state.rtt_ms, 1)} ms`);
    $("pose-rate").textContent =
        tr(state.pose_rate_hz == null ? "—" : `${fixed(state.pose_rate_hz, 1)} Hz`);
    const imuStatus = data.imu_status || "waiting";
    $("imu-preview-status").textContent = tr($("pause-view").checked ? "Plots paused" : {
        live: "Live IMU data · X / Y / Z",
        dense: "IMU upload paused during dense reconstruction",
        disabled: "IMU upload is disabled",
        offline: "Camera disconnected",
        waiting: "Waiting for IMU data",
    }[imuStatus] || "Waiting for IMU data");
    $("enable-imu").hidden = imuStatus !== "disabled";
    if (imuStatus !== "live") {
        gyroSamples.length = 0;
        accelSamples.length = 0;
    }
    applyTiming(state);
    // Until 3D is ready, use the SDK's accepted map rather than an independently
    // timed device status. The renderer below owns the displayed count once ready.
    if (!rendering)
        $("map-nodes").textContent = tr(state.received_keyframes ?? 0);
    $("loops-label").textContent =
        tr(state.map_mode === "localization" ? "Map matches" : "Loop closures");
    $("loops").textContent =
        tr((state.map_mode === "localization"
            ? state.map_matches
            : state.loop_closures) ?? 0);
    $("image-health").textContent =
        tr($("images").checked && state.image_rate_hz != null
            ? `${fixed(state.image_rate_hz, 1)} fps`
            : "");
    const pose = data.pose;
    if (pose) {
        $("position").textContent = tr(pose.p.map((v) => fixed(v)).join("  "));
        $("orientation").textContent = tr(pose.q.map((v) => fixed(v)).join("  "));
        $("velocity").textContent = tr(pose.v.map((v) => fixed(v)).join("  "));
    } else {
        $("position").textContent = tr("—");
        $("orientation").textContent = tr("—");
        $("velocity").textContent = tr("—");
    }
    const ready = state.connection === "READY";
    applyMapControls(data);
    $("port").options[0].textContent = tr(ready
        ? `Auto-detect · ${state.connection_detail || "SDK bulk"}`
        : "Auto-detect SDK device");
    if (ready && subscriptionSession !== state.session_id) {
        subscriptionSession = state.session_id;
        subscribe().catch((e) => error(e.message));
    }
    if (!ready) subscriptionSession = null;
    $("logs").textContent = tr((data.logs || [])
        .slice(-60)
        .map(logMessage)
        .filter(Boolean)
        .join("\n"));
    const boundary = `${state.run_id}:${state.epoch}`;
    if (generation !== data.generation) {
        generation = data.generation;
        rendering?.clear();
    }
    if (lastBoundary !== boundary || lastBoundary === null) {
        lastBoundary = boundary;
        rendering?.clear();
        gyroSamples.length = 0;
        accelSamples.length = 0;
        clearPreview("Waiting for left images from this run");
    }
    if (rendering) rendering.update(data);
    if (!$("pause-view").checked) {
        for (const [camera, value] of Object.entries(data.images || {}))
            image(camera, value);
        for (const sample of data.imu || []) {
            gyroSamples.push(sample.slice(1, 4));
            accelSamples.push(sample.slice(4, 7));
        }
        while (gyroSamples.length > 400) gyroSamples.shift();
        while (accelSamples.length > 400) accelSamples.shift();
        plot("gyro", gyroSamples);
        plot("accel", accelSamples);
    }
}
async function poll() {
    if (!busy && nativeViewer()) {
        busy = true;
        try {
            apply((await api("poll")).data);
        } catch (e) {
            error(e.message);
        } finally {
            busy = false;
        }
    }
    requestAnimationFrame(poll);
}
async function scene() {
    try {
        const [
            THREE,
            { OrbitControls },
            { LineSegments2 },
            { LineSegmentsGeometry },
            { LineMaterial },
            { MapLayer },
            { TrajectoryLayer },
        ] = await Promise.all([
            import("./vendor/three/three.module.js"),
            import("./vendor/three/OrbitControls.js"),
            import("./vendor/three/lines/LineSegments2.js"),
            import("./vendor/three/lines/LineSegmentsGeometry.js"),
            import("./vendor/three/lines/LineMaterial.js"),
            import("./map_layer.js"),
            import("./trajectory_layer.js"),
        ]);
        const container = $("scene"),
            world = new THREE.Scene();
        world.background = new THREE.Color("#0a1018");
        const camera = new THREE.PerspectiveCamera(50, 1, 0.01, 10000);
        camera.up.set(0, 0, 1);
        const renderer = new THREE.WebGLRenderer({ antialias: true });
        renderer.setPixelRatio(Math.min(window.devicePixelRatio || 1, 2));
        container.appendChild(renderer.domElement);
        // Apply pointer deltas immediately; no inertial tail after releasing.
        const controls = new OrbitControls(camera, renderer.domElement);
        controls.enableDamping = false;
        const scale = $("map-scale"), scaleLabel = $("map-scale-label"),
            scaleLine = $("map-scale-line"), direction = new THREE.Vector3(),
            toTarget = new THREE.Vector3();
        function updateScale(width, height) {
            camera.getWorldDirection(direction);
            const depth = toTarget.subVectors(controls.target, camera.position).dot(direction);
            const metresPerPixel = 2 * depth * Math.tan(THREE.MathUtils.degToRad(camera.getEffectiveFOV()) / 2) / height;
            const target = metresPerPixel * Math.min(120, width * 0.25);
            if (!Number.isFinite(target) || target <= 0) { scale.hidden = true; return; }
            const power = 10 ** Math.floor(Math.log10(target)), fraction = target / power,
                length = (fraction >= 5 ? 5 : fraction >= 2 ? 2 : 1) * power;
            const units = length >= 1000 ? [1000, "km"] : length >= 1 ? [1, "m"] :
                length >= .01 ? [.01, "cm"] : [.001, "mm"];
            scaleLabel.textContent = tr(`${Number((length / units[0]).toPrecision(3))} ${units[1]}`);
            scaleLine.style.width = `${length / metresPerPixel}px`;
            scale.hidden = false;
        }
        let interacting = false,
            renderNeeded = true;
        controls.addEventListener("change", () => {
            renderNeeded = true;
        });
        controls.addEventListener("start", () => {
            interacting = true;
        });
        controls.addEventListener("end", () => {
            interacting = false;
        });
        const grid = new THREE.GridHelper(20, 40, "#425b77", "#223246");
        grid.rotation.x = Math.PI / 2;
        const worldAxes = new THREE.AxesHelper(1);
        world.add(grid, worldAxes);
        const body = new THREE.Group();
        const cameras = new THREE.Group();
        body.add(cameras);
        world.add(body);
        body.visible = false;
        const mapLayer = new MapLayer();
        world.add(mapLayer.points, mapLayer.keyframes);
        const trajectory = new TrajectoryLayer();
        world.add(trajectory.line);
        let descriptorKey = "",
            targetPosition = new THREE.Vector3(),
            targetQuaternion = new THREE.Quaternion(),
            havePose = false;
        const bodyStep = new THREE.Vector3(),
            bodyRotationStep = new THREE.Quaternion();
        $("follow").addEventListener("change", () => {
            if ($("follow").checked && havePose) {
                bodyStep.subVectors(body.position, controls.target);
                camera.position.add(bodyStep);
                controls.target.copy(body.position);
                controls.update();
            }
        });
        function home(top) {
            camera.up.set(0, 0, 1);
            camera.position.set(top ? 0 : 4, top ? -0.01 : -6, top ? 10 : 4);
            controls.target.set(0, 0, 0);
            controls.update();
        }
        function clear() {
            mapLayer.clear();
            trajectory.clear();
            havePose = false;
            body.visible = false;
            renderNeeded = true;
        }
        function cameraShape(entry, z) {
            const ray = (u, v) => {
                const a = (u - entry.cx) / entry.fx,
                    b = (v - entry.cy) / entry.fy;
                return Number(entry.projection) === 1
                    ? new THREE.Vector3(a * z, Math.sin(b) * z, Math.cos(b) * z)
                    : new THREE.Vector3(a * z, b * z, z);
            };
            const points = [],
                corners = [
                    [0, 0],
                    [entry.width - 1, 0],
                    [entry.width - 1, entry.height - 1],
                    [0, entry.height - 1],
                ];
            for (let i = 0; i < 4; i++) {
                points.push(new THREE.Vector3(), ray(...corners[i]));
                const a = corners[i],
                    b = corners[(i + 1) % 4],
                    steps = Number(entry.projection) === 1 ? 24 : 1;
                for (let j = 0; j < steps; j++)
                    points.push(
                        ray(
                            a[0] + ((b[0] - a[0]) * j) / steps,
                            a[1] + ((b[1] - a[1]) * j) / steps,
                        ),
                        ray(
                            a[0] + ((b[0] - a[0]) * (j + 1)) / steps,
                            a[1] + ((b[1] - a[1]) * (j + 1)) / steps,
                        ),
                    );
            }
            return points;
        }
        function frustums(descriptors) {
            const list = descriptors.cameras || [],
                hash = JSON.stringify(list);
            if (hash === descriptorKey) return false;
            descriptorKey = hash;
            let shape = [];
            while (cameras.children.length) {
                const object = cameras.children[0];
                cameras.remove(object);
                object.geometry.dispose();
                object.material.dispose();
            }
            for (const entry of list) {
                // Represent the single VIO pose with the left camera only.
                if (entry.camera_id !== 0) continue;
                if (
                    !Array.isArray(entry.T_imu_camera) ||
                    entry.T_imu_camera.length !== 16 ||
                    !(entry.fx > 0) ||
                    !(entry.fy > 0)
                )
                    continue;
                const transform = new THREE.Matrix4().set(
                    ...entry.T_imu_camera,
                );
                const g = new LineSegmentsGeometry();
                g.setPositions(
                    cameraShape(entry, 0.25).flatMap((p) => p.toArray()),
                );
                // Screen-space width keeps the live pose legible when zoomed
                // out. Draw it over map geometry so dense points cannot hide it.
                const object = new LineSegments2(
                    g,
                    new LineMaterial({
                        color: "#35eb7f",
                        linewidth: 3,
                        depthTest: false,
                        depthWrite: false,
                    }),
                );
                object.renderOrder = 10;
                object.matrixAutoUpdate = false;
                object.matrix.copy(transform);
                cameras.add(object);
                shape = cameraShape(entry, 0.12).map((p) =>
                    p.clone().applyMatrix4(transform),
                );
                break;
            }
            mapLayer.setFrustumShape(shape);
            return true;
        }
        function update(data) {
            if (frustums(data.descriptors || {})) renderNeeded = true;
            if (data.pose && data.state.connection === "READY") {
                if (trajectory.record(data.pose) && trajectory.line.visible)
                    renderNeeded = true;
            } else trajectory.breakSegment();
            const delta = data.map_delta;
            if (delta) {
                mapLayer.apply(delta);
                renderNeeded = true;
            }
            if (data.pose) {
                const p = data.pose.p,
                    q = data.pose.q;
                if (
                    !havePose ||
                    targetPosition.x !== p[0] ||
                    targetPosition.y !== p[1] ||
                    targetPosition.z !== p[2] ||
                    targetQuaternion.x !== q[0] ||
                    targetQuaternion.y !== q[1] ||
                    targetQuaternion.z !== q[2] ||
                    targetQuaternion.w !== q[3]
                )
                    renderNeeded = true;
                targetPosition.fromArray(p);
                targetQuaternion.fromArray(q);
                if (!havePose) {
                    body.position.copy(targetPosition);
                    body.quaternion.copy(targetQuaternion);
                }
                havePose = true;
            } else {
                if (havePose) renderNeeded = true;
                havePose = false;
            }
            const keyframeCount = mapLayer.keyframeCount;
            $("map-nodes").textContent = tr(keyframeCount);
            $("point-count").textContent =
                tr(`${mapLayer.count} points · ${keyframeCount} keyframe frusta`);
            $("scene-message").textContent =
                tr(data.state.map_sync_error ||
                (data.state.calibration_ready === false
                    ? "Waiting for valid calibration; see the error above"
                    : havePose
                      ? `Map: ${data.state.map_name || "—"}`
                      : data.state.map_localization === "SEARCHING"
                        ? "Map loaded; waiting to recognize a known scene"
                        : "Waiting for initialization or a valid pose"));
        }
        home(false);
        function animate(now) {
            requestAnimationFrame(animate);
            const width = Math.max(1, container.clientWidth),
                height = Math.max(1, container.clientHeight);
            if (
                renderer.domElement.width !==
                    Math.floor(width * renderer.getPixelRatio()) ||
                renderer.domElement.height !==
                    Math.floor(height * renderer.getPixelRatio())
            ) {
                renderer.setSize(width, height, false);
                camera.aspect = width / height;
                camera.updateProjectionMatrix();
                renderNeeded = true;
            }
            const bodyVisible = havePose && $("show-body").checked,
                gridVisible = $("show-grid").checked,
                denseVisible = $("show-dense").checked,
                sparseVisible = $("show-sparse").checked;
            if (
                body.visible !== bodyVisible ||
                grid.visible !== gridVisible ||
                mapLayer.keyframes.visible !== $("show-keyframes").checked ||
                trajectory.line.visible !== $("show-trajectory").checked ||
                mapLayer.densePoints.visible !== denseVisible ||
                mapLayer.sparsePoints.visible !== sparseVisible
            )
                renderNeeded = true;
            body.visible = havePose && $("show-body").checked;
            grid.visible = worldAxes.visible = $("show-grid").checked;
            mapLayer.keyframes.visible = $("show-keyframes").checked;
            trajectory.line.visible = $("show-trajectory").checked;
            mapLayer.densePoints.visible = denseVisible;
            mapLayer.sparsePoints.visible = sparseVisible;
            if (havePose && !$("pause-view").checked) {
                bodyStep.copy(body.position);
                bodyRotationStep.copy(body.quaternion).invert();
                body.position.copy(targetPosition);
                body.quaternion.copy(targetQuaternion);
                if ($("follow").checked && !interacting) {
                    // Carry the whole view in the device frame, preserving
                    // the user's viewing offset through translation and rotation.
                    bodyRotationStep.premultiply(body.quaternion).normalize();
                    camera.position.sub(bodyStep)
                        .applyQuaternion(bodyRotationStep).add(body.position);
                    controls.target.sub(bodyStep)
                        .applyQuaternion(bodyRotationStep).add(body.position);
                    camera.up.applyQuaternion(bodyRotationStep).normalize();
                }
            }
            controls.update();
            if (renderNeeded && !$("pause-view").checked && !document.hidden) {
                updateScale(width, height);
                if (trajectory.line.visible) trajectory.prepareRender();
                if (mapLayer.keyframes.visible) mapLayer.prepareRender();
                renderer.render(world, camera);
                renderNeeded = false;
            }
        }
        requestAnimationFrame(animate);
        rendering = { update, clear, home };
        window.__svioRendererReady = true;
    } catch (e) {
        $("scene-message").textContent =
            tr(`3D is unavailable: ${e.message}. Connection and numeric data remain available.`);
        window.__svioRendererError = e.message;
    }
}
// Start consuming map deltas only after scene initialization has settled.
// A failed WebGL context must not leave a growing queue of unrenderable data.
scene().then(poll);
window.addEventListener("error", (event) => error(event.message));
