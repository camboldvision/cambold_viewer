/* SPDX-License-Identifier: Apache-2.0 */
(() => {
    "use strict";
    const $ = id => document.getElementById(id), tr = text => window.CamBoldI18n.t(text);
    const delay = ms => new Promise(resolve => setTimeout(resolve, ms));
    const pending = new Map();
    let opened = false, busy = false, active = false, paused = false, restoreDepth = false;
    let sequence = 0, minimumRevision = 0, device = "", frame = null, image = null, selected = null;
    let zoom = 1, panX = 0, panY = 0, lastFrameAt = 0, heartbeatAt = 0, noticeText = "";
    let pollGeneration = 0, pollTimer = null;
    const views = [$("epi-left"), $("epi-right")], maps = [$("epi-map-left"), $("epi-map-right")];
    const fixed = (value, digits = 3) => Number(value || 0).toFixed(digits);
    function notice(text, error = false) {
        noticeText = text;
        $("epi-notice").textContent = tr(text);
        $("epi-notice").classList.toggle("validation-error", error);
    }
    async function call(request) {
        if (typeof window.host_epipolar !== "function") throw Error("Epipolar interface unavailable. Use a matching Viewer version.");
        const raw = await window.host_epipolar(request), reply = typeof raw === "string" ? JSON.parse(raw) : raw;
        if (!reply.ok) throw Error(reply.error || "Epipolar request failed");
        return reply;
    }
    async function command(action, options = {}) {
        const reply = await call({action, ...options}), id = String(reply.request_id);
        return new Promise((resolve, reject) => {
            const timer = setTimeout(() => { pending.delete(id); reject(Error("Epipolar command timed out")); }, 7000);
            pending.set(id, {resolve, reject, timer});
        });
    }
    function controls() {
        $("epi-start").disabled = busy || active;
        $("epi-pause").disabled = busy || !active;
        $("epi-stop").disabled = busy || !active;
        $("epi-clear").disabled = busy || !frame;
        $("epi-save").disabled = busy || !frame;
        $("epi-pause").textContent = tr(paused ? "Resume" : "Pause");
        for (const name of ["target", "layout", "rows", "cols", "spacing"]) $("epi-" + name).disabled = busy || active;
    }
    function nativePoint(canvas, event) {
        const rect = canvas.getBoundingClientRect();
        const x = (event.clientX - rect.left) * canvas.width / rect.width;
        const y = (event.clientY - rect.top) * canvas.height / rect.height;
        return frame.projection === 1 ? [y, frame.height - 1 - x] : [x, y];
    }
    function setupCanvas(canvas) {
        const rotated = frame.projection === 1;
        const w = rotated ? frame.height : frame.width, h = rotated ? frame.width : frame.height;
        if (canvas.width !== w || canvas.height !== h) { canvas.width = w; canvas.height = h; }
        const ctx = canvas.getContext("2d");
        ctx.setTransform(1, 0, 0, 1, 0, 0); ctx.clearRect(0, 0, w, h);
        if (rotated) { ctx.translate(frame.height, 0); ctx.rotate(Math.PI / 2); }
        return ctx;
    }
    function heatColor(error, scale) {
        const t = Math.max(0, Math.min(1, error / scale));
        return `hsl(${225 * (1 - t)},85%,55%)`;
    }
    function metrics() {
        if (!frame) { $("epi-metrics").textContent = ""; return; }
        const current = frame.current, total = frame.total;
        $("epi-metrics").replaceChildren();
        const items = [
            ["Resolution", `${frame.width} × ${frame.height}`], ["Detection rate", fixed(frame.fps, 1) + " fps"],
            ["Matched corners", current.count], ["Mean absolute error", current.count ? fixed(current.mae) + " px" : "—"],
            ["RMS error", current.count ? fixed(current.rms) + " px" : "—"], ["Maximum error", current.count ? fixed(current.max) + " px" : "—"],
            ["Accumulated RMS", total.count ? fixed(total.rms) + " px" : "—"], ["Valid frames", frame.valid_frames],
        ];
        for (const [label, value] of items) {
            const cell = document.createElement("div"), caption = document.createElement("span"), number = document.createElement("strong");
            caption.textContent = tr(label); number.textContent = value;
            cell.append(caption, number); $("epi-metrics").append(cell);
        }
    }
    function render() {
        if (!frame || !image) return;
        const scale = Math.max(0.01, Number($("epi-scale").value) || 1);
        for (let eye = 0; eye < 2; ++eye) {
            const ctx = setupCanvas(views[eye]);
            ctx.drawImage(image, eye * frame.width, 0, frame.width, frame.height, 0, 0, frame.width, frame.height);
            const point = frame.points.find(p => p[0] === selected);
            if (point) {
                ctx.strokeStyle = "#ffd45a"; ctx.lineWidth = 0.8;
                ctx.beginPath(); ctx.moveTo(0, point[2]); ctx.lineTo(frame.width, point[2]); ctx.stroke();
            }
            for (const p of frame.points) {
                const x = p[eye ? 3 : 1], y = p[eye ? 4 : 2];
                ctx.strokeStyle = p[0] === selected ? "#fff" : heatColor(Math.abs(p[5]), scale);
                ctx.lineWidth = p[0] === selected ? 1.8 : 1;
                ctx.beginPath(); ctx.arc(x, y, p[0] === selected ? 4 : 2.3, 0, 2 * Math.PI); ctx.stroke();
                if ($("epi-ids").checked || p[0] === selected) {
                    ctx.font = "10px sans-serif"; ctx.fillStyle = "#fff"; ctx.strokeStyle = "#000"; ctx.lineWidth = 2;
                    ctx.strokeText(String(p[0]), x + 4, y - 4); ctx.fillText(String(p[0]), x + 4, y - 4);
                }
            }
            views[eye].style.transform = `translate(${panX}px,${panY}px) scale(${zoom})`;
            const map = setupCanvas(maps[eye]), grid = frame.grids[eye];
            for (let index = 0; index < grid.cells.length; ++index) {
                const cell = grid.cells[index], x = index % grid.columns * grid.cell_size, y = Math.floor(index / grid.columns) * grid.cell_size;
                map.fillStyle = cell[0] ? heatColor(cell[3], scale) : "#293443";
                map.fillRect(x, y, Math.min(grid.cell_size, frame.width - x) - 1, Math.min(grid.cell_size, frame.height - y) - 1);
            }
        }
        $("epi-legend").textContent = tr("RMS") + ` · 0 → ${scale} px · ` + tr("Grey: unobserved");
        const point = frame.points.find(p => p[0] === selected);
        $("epi-selected").textContent = point ? `${tr("Corner")} ${point[0]} · L (${fixed(point[1], 2)}, ${fixed(point[2], 2)}) · R (${fixed(point[3], 2)}, ${fixed(point[4], 2)}) · ${tr("Signed error")} ${fixed(point[5], 4)} px` : tr("Error is measured perpendicular to the epipolar line, in native rectified pixels.");
        metrics();
    }
    async function depth(enabled) {
        const reply = await window.host_set_stereo(enabled ? 1 : 0);
        if (!reply?.ok) throw Error("Cannot change depth preview state");
        for (let attempt = 0; attempt < 100; ++attempt) {
            const status = await window.host_get_state();
            if (!status.connected || (device && status.device_id !== device)) throw Error("Camera is offline");
            const ack = status.stereo_enable_reply || {};
            if (String(ack.request_id) === String(reply.request_id) && ack.completed) {
                if (ack.result) throw Error("Cannot change depth preview state");
                return;
            }
            await delay(50);
        }
        throw Error("Depth preview request timed out");
    }
    async function restorePreview() {
        if (!restoreDepth) return;
        const status = await window.host_get_state();
        if (!status.connected || status.device_id !== device) { restoreDepth = false; return; }
        // The shared-memory server observes the closed lease asynchronously.
        for (let attempt = 0; attempt < 12; ++attempt) {
            try { await depth(true); restoreDepth = false; return; }
            catch (error) { if (attempt === 11) throw error; await delay(75); }
        }
    }
    const dimensions = {aprilgrid:[6,6],charuco:[40,50],chessboard:[6,9]};
    let board = "aprilgrid";
    $("epi-target").addEventListener("change", () => {
        dimensions[board] = [$("epi-rows").value, $("epi-cols").value];
        board = $("epi-target").value;
        const charuco = board === "charuco", chess = board === "chessboard";
        $("epi-gap-field").hidden = board !== "aprilgrid";
        $("epi-layout-field").hidden = !charuco;
        $("epi-row-name").textContent = tr(chess ? "Inner corner rows" : charuco ? "Square rows" : "Tag rows");
        $("epi-col-name").textContent = tr(chess ? "Inner corner columns" : charuco ? "Square columns" : "Tag columns");
        $("epi-board-hint").textContent = tr(chess
            ? "Count inner corners. All corners must be visible in both images."
            : "Partial views are supported. Only matching corner IDs are used.");
        ["rows", "cols"].forEach((key, i) => {
            const field = $("epi-" + key);
            field.min = chess ? 2 : charuco ? 3 : 1;
            if (chess) field.removeAttribute("max");
            else field.max = charuco ? 666 : 587;
            field.value = dimensions[board][i];
        });
    });
    async function start() {
        const rows=Number($("epi-rows").value), cols=Number($("epi-cols").value);
        const spacing=Number($("epi-spacing").value);
        const parameters={target_type:board,rows,cols};
        const integral=Number.isInteger(rows) && Number.isInteger(cols);
        if (board==="chessboard") {
            if (!integral || rows<2 || cols<2 || rows*cols>2147483647)
                throw Error("Check the chessboard inner corner counts");
        } else if (board==="charuco") {
            parameters.charuco_layout=Number($("epi-layout").value);
            if (!integral || rows<3 || cols<3 || rows*cols>2000 || (rows-1)*(cols-1)<12)
                throw Error("Check the ChArUco parameters");
            if (cols % 2 === 1 && !parameters.charuco_layout)
                throw Error("Select the top-left square for an odd number of ChArUco columns");
        } else {
            if (!integral || rows<1 || cols<1 || rows*cols<2 || rows*cols>587 || spacing<0 || spacing>2)
                throw Error("Check the AprilGrid parameters");
            parameters.spacing=spacing;
        }
        await call({action:"preflight"});
        const status = await window.host_get_state();
        device = status.device_id;
        restoreDepth = Boolean(status.stereo?.flags & 8);
        if (restoreDepth) await depth(false);
        try {
            const result = await command("start", parameters);
            active = true; paused = false; minimumRevision = result.revision;
            frame = image = null; sequence = 0; selected = null;
            zoom = 1; panX = panY = 0; lastFrameAt = performance.now();
            notice("Waiting for rectified frames...");
        } catch (error) { await restorePreview(); throw error; }
    }
    async function stop() {
        if (active) {
            const status = await window.host_get_state();
            if (status.connected && status.device_id === device) await command("stop");
        }
        active = paused = false;
        await restorePreview();
        notice("Validation stopped");
    }
    async function operate(operation) {
        if (busy) return;
        busy = true; controls();
        try { await operation(); }
        catch (error) { notice(error.message, true); }
        finally { busy = false; controls(); }
    }
    function resetAccumulation(revision) {
        minimumRevision = revision;
        if (!frame) return;
        frame.revision = revision;
        frame.total = {count:0, mae:0, rms:0, max:0}; frame.valid_frames = frame.processed_frames = 0;
        for (const grid of frame.grids) for (const cell of grid.cells) cell.fill(0);
        render();
    }
    async function save() {
        const escape = value => String(value).replace(/[&<>"']/g, c => ({"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;","'":"&#39;"}[c]));
        const titles = ["Rectified left image", "Rectified right image", "Left image error distribution", "Right image error distribution"];
        const pictures = [...views, ...maps].map((canvas, index) => `<figure><figcaption>${escape(tr(titles[index]))}</figcaption><img src="${canvas.toDataURL("image/png")}"></figure>`).join("");
        const html = `<!doctype html><html lang="${window.CamBoldI18n.language}"><meta charset="utf-8"><title>${escape(tr("Epipolar validation"))}</title><style>body{font:15px system-ui;max-width:1400px;margin:24px auto;padding:0 20px;color:#172431}main{display:grid;grid-template-columns:1fr 1fr;gap:20px}figure{margin:0}img{max-width:100%}pre{white-space:pre-wrap}figcaption{margin:12px 0}details{margin-top:24px}</style><h1>${escape(tr("Epipolar validation"))}</h1><p>${escape(device)} · ${escape(new Date().toLocaleString())} · ${frame.width} × ${frame.height}</p><p>${escape($("epi-metrics").innerText)}<br>${escape($("epi-legend").textContent)}</p><main>${pictures}</main><details><summary>${escape(tr("Measurement data"))}</summary><pre>${escape(JSON.stringify(frame, null, 2))}</pre></details></html>`;
        const result = await call({action:"export", html});
        if (result.path) notice(tr("Report saved") + ": " + result.path);
    }
    async function poll(generation) {
        if (!opened || generation !== pollGeneration) return;
        try {
            const result = await call({action:"poll", after:sequence});
            if (!opened || generation !== pollGeneration) return;
            if (device && result.device_id && result.device_id !== device) {
                active = paused = restoreDepth = false; frame = image = null; sequence = 0; minimumRevision = 0;
                device = result.device_id;
                notice("Selected camera changed; start a new validation", true);
            }
            for (const reply of result.replies || []) {
                const task = pending.get(String(reply.request_id));
                if (!task) continue;
                pending.delete(String(reply.request_id)); clearTimeout(task.timer);
                if (reply.data?.ok) task.resolve(reply.data); else task.reject(Error(reply.data?.error || "Epipolar request failed"));
            }
            const state = result.status || {};
            if (Number(state.revision) >= minimumRevision && state.error) {
                active = Boolean(state.active); paused = Boolean(state.paused);
                notice(state.error, true);
                if (!active && !busy && restoreDepth) await restorePreview();
            }
            if (result.frame && result.jpeg && result.frame.revision >= minimumRevision) {
                const decoded = new Image();
                decoded.src = "data:image/jpeg;base64," + result.jpeg;
                await decoded.decode();
                if (opened && generation === pollGeneration && result.frame.revision >= minimumRevision) {
                    frame = result.frame; image = decoded; sequence = result.sequence; lastFrameAt = performance.now();
                    notice(frame.current.count ? "Validation running" :
                        frame.target_type==="chessboard" ? "Full chessboard required in both images. Frame skipped." :
                        "No matching board corners in this frame");
                    render();
                }
            } else if (active && !paused && performance.now() - lastFrameAt > 2000 && !state.error) notice("Waiting for rectified frames...", true);
            if (active && performance.now() - heartbeatAt > 2000) { heartbeatAt = performance.now(); await call({action:"status"}); }
        } catch (error) { notice(error.message, true); }
        controls();
        if (opened && generation === pollGeneration) pollTimer = setTimeout(() => poll(generation), 50);
    }
    async function close() {
        if (busy) return;
        await operate(stop);
        if (active) return;
        opened = false;
        ++pollGeneration; clearTimeout(pollTimer);
        $("epipolar-dialog").close();
    }
    $("epipolar-open").addEventListener("click", () => {
        if (opened) return;
        opened = true; controls(); $("epipolar-dialog").showModal(); poll(++pollGeneration);
    });
    $("epi-start").addEventListener("click", () => operate(start));
    $("epi-stop").addEventListener("click", () => operate(stop));
    $("epi-pause").addEventListener("click", () => operate(async () => {
        const result = await command(paused ? "resume" : "pause"); paused = result.paused; minimumRevision = result.revision;
        notice(paused ? "Validation paused" : "Validation running");
    }));
    $("epi-clear").addEventListener("click", () => operate(async () => { const result = await command("clear"); resetAccumulation(result.revision); }));
    $("epi-save").addEventListener("click", () => operate(save));
    $("epi-close").addEventListener("click", close);
    $("epipolar-dialog").addEventListener("cancel", event => { event.preventDefault(); close(); });
    $("epi-reset-view").addEventListener("click", () => { zoom = 1; panX = panY = 0; render(); });
    $("epi-ids").addEventListener("change", render); $("epi-scale").addEventListener("input", render);
    for (const [eye, canvas] of views.entries()) {
        canvas.addEventListener("wheel", event => { event.preventDefault(); zoom = Math.max(1, Math.min(8, zoom * Math.exp(-event.deltaY * 0.001))); render(); }, {passive:false});
        let drag = null;
        canvas.addEventListener("pointerdown", event => { if (!frame) return; drag = {x:event.clientX, y:event.clientY, px:panX, py:panY, moved:false}; canvas.setPointerCapture(event.pointerId); });
        canvas.addEventListener("pointermove", event => {
            if (!drag) return;
            const dx = event.clientX - drag.x, dy = event.clientY - drag.y;
            if (Math.hypot(dx, dy) > 3) drag.moved = true;
            if (drag.moved) { panX = drag.px + dx; panY = drag.py + dy; render(); }
        });
        canvas.addEventListener("pointerup", event => {
            if (!drag || !frame) return;
            if (!drag.moved) {
                const [x,y] = nativePoint(canvas, event);
                let closest = 15, id = null;
                for (const p of frame.points) { const d = Math.hypot(p[eye ? 3 : 1] - x, p[eye ? 4 : 2] - y); if (d < closest) { closest = d; id = p[0]; } }
                selected = id; render();
            }
            drag = null;
        });
        canvas.addEventListener("pointercancel", () => { drag = null; });
    }
    maps.forEach((canvas, eye) => canvas.addEventListener("pointermove", event => {
        if (!frame) return;
        const [x,y] = nativePoint(canvas,event), grid = frame.grids[eye];
        if (x < 0 || y < 0 || x >= frame.width || y >= frame.height) return;
        const c = Math.floor(x / grid.cell_size), r = Math.floor(y / grid.cell_size), cell = grid.cells[r * grid.columns + c];
        if (!cell[0]) { $("epi-cell").textContent = `${tr(eye ? "Right" : "Left")} (${c + 1}, ${r + 1}) · ${tr("Unobserved")}`; return; }
        $("epi-cell").textContent = `${tr(eye ? "Right" : "Left")} (${c + 1}, ${r + 1}) · ${tr("Samples")} ${cell[0]} · ${tr("Signed error")} ${fixed(cell[1])} px · MAE ${fixed(cell[2])} px · RMS ${fixed(cell[3])} px · ${tr("Maximum error")} ${fixed(cell[4])} px`;
    }));
    window.addEventListener("camboldlanguagechange", () => { if (opened) { notice(noticeText); controls(); render(); } });
})();
