/* SPDX-License-Identifier: Apache-2.0 */
(() => {
    "use strict";
    const tr = window.CamBoldI18n.t;
    const $ = id => document.getElementById(id);
    const pause = ms => new Promise(resolve => setTimeout(resolve, ms));
    let sequence = 0, status = {}, busy = false, online = false, queryAt = 0;
    let lastHeartbeat = 0, heartbeatAt = 0, lastCostKey = "", cost = [], commandError = "";
    const acknowledgements = new Map();
    const phases = ["validate", "left", "right", "stereo", "imu_initialize", "joint", "check"];
    const labels = {
        idle:"Waiting for a task", ready:"Calibration mode ready", collect:"Collecting data", validate:"Checking captured data",
        left:"Calibrating left intrinsics", right:"Calibrating right intrinsics", stereo:"Calibrating stereo intrinsics and extrinsics",
        imu_initialize:"Camera–IMU initialization", joint:"Camera–IMU joint optimization", check:"Validating calibration",
        report:"Generating detailed report", save:"Writing and verifying", done:"Calibration completed", cancelled:"Task cancelled", error:"Calibration failed", allan_fit:"Fitting IMU noise"
    };
    const time = seconds => {
        seconds = Math.max(0, Math.floor(seconds || 0));
        return `${String(Math.floor(seconds / 60)).padStart(2,"0")}:${String(seconds % 60).padStart(2,"0")}`;
    };
    function notice(text, error = false) {
        $("notice").textContent = tr(text);
        $("notice").classList.toggle("error", error);
    }
    async function call(request) {
        if (typeof window.parent.host_calibration !== "function")
            throw Error("Calibration interface unavailable. Use a matching Viewer version.");
        const value = await window.parent.host_calibration(request);
        const reply = typeof value === "string" ? JSON.parse(value) : value;
        if (!reply.ok) throw Error(reply.error || "Calibration request failed");
        return reply;
    }
    function confirm(title, message) {
        $("confirm-title").textContent = tr(title);
        $("confirm-message").textContent = tr(message);
        const dialog = $("confirm");
        dialog.returnValue = "cancel";
        return new Promise(resolve => {
            dialog.addEventListener("close", () => resolve(dialog.returnValue === "ok"), {once:true});
            dialog.showModal();
        });
    }
    function setControls() {
        const active = !!status.active;
        const collecting = status.task === "camera" || status.task === "imu";
        const solving = status.task === "solving";
        const available = online && active && status.hardware_ready && !collecting && !solving && !busy;
        $("enter").disabled = !online || active || busy;
        $("show-report").disabled = !online;
        $("leave").disabled = !online || !active || collecting || solving || busy;
        $("start-imu").disabled = !available;
        $("stop-imu").disabled = !online || status.task !== "imu" || busy;
        $("start-camera").disabled = !available || !status.noise_available;
        $("solve").disabled = !online || status.task !== "camera" || status.frames < 60 || status.imu_samples < 1000 || busy;
        $("fit-imu").disabled = !online || status.task !== "imu" || status.quiet_elapsed_s < 7200 || busy;
        $("cancel").disabled = !online || (!collecting && !solving) || busy || status.phase === "save";
        for (const id of ["camera-model", "target-type", "layout", "rows", "cols", "tag-size", "spacing"]) $(id).disabled = collecting || solving || busy;
    }
    function drawCost() {
        const c = $("cost"), ctx = c.getContext("2d"), width = c.clientWidth;
        c.width = width * devicePixelRatio;
        c.height = 90 * devicePixelRatio;
        ctx.scale(devicePixelRatio, devicePixelRatio);
        if (cost.length < 2 || !width) return;
        const values = cost.map(x => Math.log10(Math.max(x, 1e-12)));
        const lo = Math.min(...values), hi = Math.max(...values);
        ctx.strokeStyle = "#66b2f4"; ctx.lineWidth = 1.5; ctx.beginPath();
        values.forEach((v, i) => {
            const x = 8 + i * (width - 16) / (values.length - 1);
            const y = 78 - (v - lo) * 60 / Math.max(hi - lo, 1e-8);
            if (i) ctx.lineTo(x, y); else ctx.moveTo(x, y);
        });
        ctx.stroke();
    }
    const boardValues = {aprilgrid:[6,6,"0.0352"],charuco:[40,50,""]};
    const aprilGuide = $("board-guide").textContent, aprilHint = $("board-hint").textContent;
    let board = "aprilgrid";
    function selectBoard(type) {
        if (type === board) return;
        const ids = ["rows","cols","tag-size"];
        boardValues[board] = ids.map(id => $(id).value);
        board = $("target-type").value = type;
        const charuco = type === "charuco";
        $("gap-field").hidden = charuco;
        $("layout-field").hidden = !charuco;
        $("row-name").textContent = tr(charuco ? "Square rows" : "Tag rows");
        $("col-name").textContent = tr(charuco ? "Square columns" : "Tag columns");
        $("size-name").textContent = tr(charuco ? "Square size (m)" : "Black tag size (m)");
        $("board-guide").textContent = tr(charuco ? "Use a DICT_7X7_1000 ChArUco board. Keep it fixed and move the camera slowly across both images at different angles." : aprilGuide);
        $("board-hint").textContent = tr(charuco ? "Count all squares, including the outer ring. Measure the full square edge, not the marker." : aprilHint);
        for (const id of ["rows","cols"]) {
            $(id).min = charuco ? 3 : 1;
            $(id).max = charuco ? 666 : 587;
        }
        ids.forEach((id,i) => $(id).value = boardValues[board][i]);
    }
    $("target-type").addEventListener("change", () => selectBoard($("target-type").value));
    function render(s) {
        if (s.target_type && (s.task==="camera" || s.task==="solving")) {
            selectBoard(s.target_type);
            $("camera-model").value = s.camera_model;
            $("rows").value = s.rows;
            $("cols").value = s.cols;
            $("tag-size").value = s.square_size_m ?? s.tag_size_m;
            if (s.charuco_layout != null) $("layout").value = s.charuco_layout;
            if (s.spacing != null) $("spacing").value = s.spacing;
        }
        status = s;
        if (!s.active) {
            $("preview").hidden = true;
            $("preview").removeAttribute("src");
            $("empty").hidden = false;
        }
        $("phase").textContent = tr(s.active && s.phase === "ready" && !s.hardware_ready ? "Preparing camera" : labels[s.phase] || s.phase || "Waiting for a task");
        $("step").textContent = tr(s.step || "Enter calibration mode and select a capture task.");
        $("countdown").textContent = tr(time(s.remaining_s ?? 7200));
        $("quiet").textContent = tr(time(s.quiet_elapsed_s));
        $("static-progress").style.width = Math.min(100, 100 * (s.quiet_elapsed_s || 0) / 7200) + "%";
        $("imu").textContent = tr(s.imu_hz ? `${s.imu_hz.toFixed(1)} Hz / ${(s.imu_samples || 0).toLocaleString()}` : "—");
        $("resets").textContent = tr(s.static_resets || 0);
        $("noise").textContent = tr(s.noise_available ? "Valid IMU noise parameters are present in the YAML; joint calibration is available." : s.noise_error || "No valid IMU noise parameters were found. Complete static calibration first.");
        $("frames").textContent = tr(`${s.frames || 0} / ${s.processed_frames || 0}`);
        $("coverage").textContent = tr((s.coverage_percent || [0, 0]).map(n => n.toFixed(1) + "%").join(" / "));
        $("phase-time").textContent = tr(time(s.phase_elapsed_s));
        $("iteration").textContent = tr(s.iteration ? `Iteration ${s.iteration} / limit ${s.max_iterations}` : s.total ? `${s.completed} / ${s.total}` : "—");
        $("eta").textContent = tr(s.stage_eta_range_s ? `${time(s.stage_eta_range_s[0])} ～ ${time(s.stage_eta_range_s[1])}` :
            s.iteration_budget_s ? `About ${time(s.iteration_budget_s)} to the iteration limit` : s.task === "solving" ? "Estimating" : "—");
        $("detail").textContent = tr(s.iteration ?
            `Average ${(s.mean_iteration_s || 0).toFixed(2)} s per iteration; may converge earlier. Last progress ${time(s.progress_age_s)} ago.` :
            `Last progress ${time(s.progress_age_s)} ago. IMU samples dropped during capture: ${s.imu_drops || 0}.`);
        const stage = ["report", "save"].includes(s.phase) ? 6 : phases.indexOf(s.phase);
        [...$("stages").children].forEach((e, i) => {
            e.classList.toggle("active", i === stage);
            e.classList.toggle("done", s.phase === "done" || (stage >= 0 && i < stage));
        });
        $("solve-progress").style.width = s.phase === "done" ? "100%" : Math.max(0, stage) * 100 / 7 + "%";
        $("solve-progress").classList.toggle("working", s.task === "solving");
        const error = commandError || s.error || s.hardware_error;
        if (error) notice(error, true);
        else if (s.warning) notice(s.warning);
        else notice(s.active ? "Calibration mode is using the bulk data channel; raw UVC preview remains available." : "Raw UVC preview remains available. Calibration mode pauses regular IMU, depth and SLAM bulk transfers.");
        const key = s.phase + ":" + s.iteration;
        if (s.cost > 0 && key !== lastCostKey) {
            if (s.phase !== lastCostKey.split(":")[0]) cost = [];
            lastCostKey = key; cost.push(s.cost);
            if (cost.length > 260) cost.shift();
            drawCost();
        }
        setControls();
    }
    async function requestReply(request) {
        const r = await call(request), deadline = performance.now() + 8000;
        while (!acknowledgements.has(r.request_id)) {
            if (performance.now() > deadline) throw Error("The camera did not confirm the calibration request. Check the connection and read task status.");
            await pause(25);
        }
        const reply = acknowledgements.get(r.request_id);
        acknowledgements.delete(r.request_id);
        if (!reply?.ok) throw Error(reply?.error || "The camera rejected the calibration request");
        return reply;
    }
    const command = (action, options = {}) => requestReply({action, ...options});
    let reportGeneration = 0;
    async function loadReport() {
        const generation = ++reportGeneration, kind = $("report-kind").value;
        $("report-refresh").disabled = $("report-kind").disabled = true;
        $("report-frame").hidden = true;
        $("report-state").textContent = tr("Reading camera report…");
        try {
            let revision = 0, total = 0, text = "", hash = 2166136261;
            do {
                const reply = await requestReply({action:"report", kind, revision, offset:text.length});
                if (generation !== reportGeneration || !$("report-dialog").open) return;
                const part = reply.report_chunk;
                if (!part || part.kind !== kind || part.offset !== text.length ||
                    !Number.isInteger(part.total) || part.total <= 0 || part.total > 2 * 1024 * 1024 ||
                    !Number.isInteger(part.revision) || part.revision < 0 || part.revision > 0xffffffff ||
                    typeof part.data !== "string" || !part.data.length || /[^\x00-\x7f]/.test(part.data) ||
                    text.length + part.data.length > part.total ||
                    (text.length && (part.revision !== revision || part.total !== total)))
                    throw Error("Incomplete calibration report. Read it again.");
                revision = part.revision; total = part.total;
                text += part.data;
                for (let i = 0; i < part.data.length; ++i)
                    hash = Math.imul(hash ^ part.data.charCodeAt(i), 16777619) >>> 0;
                $("report-state").textContent = tr(`Reading report: ${(text.length * 100 / total).toFixed(0)}% · ${(total / 1024).toFixed(1)} KiB`);
            } while (text.length < total);
            if (hash !== revision) throw Error("Calibration report checksum failed. Read it again.");
            const report = JSON.parse(text);
            if (report?.version !== 1 || report.kind !== kind)
                throw Error("Unsupported calibration report version");
            const frame = $("report-frame");
            await new Promise((resolve, reject) => {
                const timer = setTimeout(() => reject(Error("Report page load timed out")), 6000);
                frame.onload = () => { clearTimeout(timer); resolve(); };
                frame.src = "report.html";
            });
            if (generation !== reportGeneration || !$("report-dialog").open) return;
            frame.hidden = false;
            frame.contentWindow.postMessage({type:"calibration-report", report}, location.origin);
            $("report-state").textContent = tr(kind === "current" ?
                "Parameters read directly from camera_imu_calibration.yaml." :
                `Report generated at ${report.created_utc || "—"}. The parameter snapshot is at the end.`);
        } catch (error) {
            if (generation === reportGeneration) $("report-state").textContent = tr(error.message || String(error));
        } finally {
            if (generation === reportGeneration) $("report-refresh").disabled = $("report-kind").disabled = false;
        }
    }
    $("show-report").onclick = () => { $("report-dialog").showModal(); loadReport(); };
    $("report-refresh").onclick = loadReport;
    $("report-kind").onchange = loadReport;
    $("report-close").onclick = () => $("report-dialog").close();
    $("report-dialog").addEventListener("close", () => {
        ++reportGeneration;
        $("report-frame").src = "about:blank";
        $("report-refresh").disabled = $("report-kind").disabled = false;
    });
    async function enter() {
        const pre = await call({action:"preflight"});
        let message = "Entering calibration mode pauses regular IMU, depth and SLAM bulk transfers. Raw UVC preview remains available.";
        if (pre.recording) message += "The current recording must be stopped first.";
        if (pre.slam_running) message += "The current SLAM session must be stopped and its map saved first.";
        if (!await confirm("Enter camera calibration", message)) return;
        if (pre.recording) await window.parent.host_stop_bag();
        if (pre.slam_running) {
            let r = await window.parent.viewer({action:"command", command:"STOP"});
            r = typeof r === "string" ? JSON.parse(r) : r;
            if (!r.ok) throw Error(r.error);
            for (let i = 0; i < 300; ++i) {
                await pause(100);
                if (!(await call({action:"preflight"})).slam_running) break;
                if (i === 299) throw Error("SLAM has not stopped yet. Try again shortly.");
            }
        }
        await command("enter");
    }
    function bind(id, fn) {
        $(id).addEventListener("click", async () => {
            if (busy) return;
            busy = true; commandError = ""; setControls();
            try { await fn(); }
            catch (e) { commandError = e.message || String(e); notice(commandError, true); }
            finally { busy = false; setControls(); }
        });
    }
    bind("enter", enter);
    bind("leave", () => command("leave"));
    bind("start-imu", async () => {
        if (await confirm("Start static IMU capture", "Fix the camera in place and keep it still with stable power for at least 120 minutes. Motion or interrupted data restarts the timer."))
            await command("start_imu");
    });
    bind("start-camera", async () => {
        const rows = Number($("rows").value), cols = Number($("cols").value);
        const size = Number($("tag-size").value), spacing = Number($("spacing").value);
        const camera_model = $("camera-model").value, charuco = board === "charuco";
        const charuco_layout = Number($("layout").value);
        if (charuco && cols % 2 === 1 && !charuco_layout)
            throw Error("Select the top-left square for an odd number of ChArUco columns");
        if (!Number.isInteger(rows) || !Number.isInteger(cols) || !(size > 0 && size <= 2) ||
            (charuco ? rows<3 || cols<3 || rows*cols>2000 || (rows-1)*(cols-1)<12 :
             rows<1 || cols<1 || rows*cols<2 || rows*cols>587 || !Number.isFinite(spacing) || spacing<0 || spacing>2))
            throw Error(charuco ? "Check the ChArUco parameters" : "Check the AprilGrid parameters");
        const details = charuco
            ? `ChArUco · ${rows} square rows × ${cols} square columns, square size ${size} m.`
            : `Target: ${rows} rows × ${cols} columns, black tag size ${size} m, gap ratio ${spacing}. Keep the target fixed; move the camera to cover image edges and corners and rotate around multiple axes.`;
        const model = $("camera-model").selectedOptions[0].textContent;
        if (await confirm("Start joint capture", model + "\n" + details))
            await command("start_camera", {camera_model, target_type:board, rows, cols,
                ...(charuco ? {square_size_m:size, charuco_layout} : {tag_size_m:size, spacing})});
    });
    bind("solve", async () => {
        if (await confirm("Finish capture and calibrate", "Confirm both images have good coverage and the capture includes multi-axis motion. The solver will show stages, iterations and elapsed time."))
            await command("solve");
    });
    bind("fit-imu", () => command("solve"));
    const cancelTask = async () => {
        const imu = status.task === "imu";
        if (await confirm(imu ? "Stop static IMU capture" : "Cancel calibration", imu ?
            "Stop capture and discard unsaved data? Existing calibration files are kept." : "Cancel the current task and keep existing calibration files?"))
            await command("cancel");
    };
    bind("stop-imu", cancelTask);
    bind("cancel", cancelTask);
    async function poll() {
        try {
            if (performance.now() - heartbeatAt > 2000 && performance.now() - queryAt > 2000) {
                queryAt = performance.now(); await call({action:"status"});
            }
            const visible = !window.parent.document.getElementById("tab-calibration")?.hidden;
            const r = await call({action:"poll", after:sequence, preview:visible});
            online = true;
            for (const reply of r.replies || []) {
                acknowledgements.set(reply.request_id, reply.data);
                if (acknowledgements.size > 64) acknowledgements.delete(acknowledgements.keys().next().value);
            }
            if (r.status?.version && r.status.heartbeat_ns !== lastHeartbeat) {
                lastHeartbeat = r.status.heartbeat_ns; heartbeatAt = performance.now(); render(r.status);
            }
            if (r.jpeg && status.active) {
                sequence = r.sequence; $("preview").src = "data:image/jpeg;base64," + r.jpeg;
                $("preview").hidden = false; $("empty").hidden = true;
            }
            const fresh = heartbeatAt && performance.now() - heartbeatAt < 2500;
            $("heartbeat").textContent = tr(fresh ? "Connected · Status healthy" : "Waiting for camera status");
            $("connection").textContent = tr(fresh ? "Camera online" : "Waiting for status");
            $("connection").classList.toggle("online", !!fresh);
        } catch (e) {
            online = false; sequence = 0; lastHeartbeat = 0;
            $("connection").textContent = tr("Not connected"); $("heartbeat").textContent = tr("Connection interrupted");
        } finally { setControls(); setTimeout(poll, 25); }
    }
    new ResizeObserver(drawCost).observe($("cost"));
    poll();
})();
