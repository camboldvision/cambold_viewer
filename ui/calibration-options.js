/* SPDX-License-Identifier: Apache-2.0 */
// The camera and epipolar pages use the same device capabilities. Defaults
// below apply only to firmware predating the capability lists.
window.CamBoldCalibrationOptions = class {
    constructor(epipolar) {
        this.epipolar = epipolar;
        const prefix = epipolar ? "epi-" : "";
        const field = id => document.getElementById(prefix + id);
        this.field = field;
        this.select = field(epipolar ? "target" : "target-type");
        this.models = epipolar ? null : field("camera-model");
        this.saved = new Map();
        this.hint = field("board-hint").textContent;
        this.select.addEventListener("change", () => this.choose(this.select.value));
        this.clear();
    }

    clear() {
        this.key = "";
        this.signature = null;
        this.options = new Map();
        this.saved.clear();
        this.select.replaceChildren();
        this.models?.replaceChildren();
        this.field("layout").replaceChildren();
    }

    update(status) {
        if (status.heartbeat_ns == null) {
            if (this.signature) this.clear();
            return;
        }
        const signature = JSON.stringify([status.legacy_charuco, status.legacy_chessboard,
                                          status.camera_models, status.calibration_targets,
                                          status.charuco_dictionaries]);
        if (signature === this.signature) return;
        this.signature = signature;
        const tr = window.CamBoldI18n.t;
        if (this.models) {
            const models = status.camera_models ?? [
                {id:"triplesphere",label:"Triple Sphere"},
                ...(!status.legacy_charuco ? [] : [{id:"kb4",label:"Kannala–Brandt (KB4)"}])
            ];
            const previous = this.models.value;
            this.models.replaceChildren(...models.map(m => new Option(m.label, m.id)));
            if (models.some(m => m.id === previous)) this.models.value = previous;
        }
        const targets = status.calibration_targets ?? [
            {id:"aprilgrid",label:"AprilGrid · Tag36h11",max_markers:587,default_rows:6,default_cols:6},
            {id:"chessboard",label:"Chessboard",default_rows:6,default_cols:9,calibration:false,epipolar:status.legacy_chessboard === true},
            ...(status.legacy_charuco ? [{id:"charuco",label:"ChArUco"}] : [])
        ];
        const dictionaries = status.charuco_dictionaries ?? [
            {name:"DICT_7X7_1000",max_markers:1000,default_rows:40,default_cols:50}
        ];
        this.options = new Map();
        for (const target of targets) {
            if (target[this.epipolar ? "epipolar" : "calibration"] === false) continue;
            if (target.id === "charuco") {
                for (const d of dictionaries) {
                    this.options.set("charuco:" + d.name, {...target, ...d,
                        dictionary:status.charuco_dictionaries ? d.name : "",
                        label:target.label + " · " + d.name});
                }
            } else if (target.id === "aprilgrid" || (this.epipolar && target.id === "chessboard")) {
                this.options.set(target.id, target);
            }
        }
        this.select.replaceChildren(...Array.from(this.options,
            ([key, item]) => new Option(tr(item.label), key)));
        this.choose(this.options.has(this.key) ? this.key : this.select.value);
    }

    choose(key) {
        const item = this.options.get(key);
        const field = this.field, tr = window.CamBoldI18n.t;
        if (this.key && this.key !== key)
            this.saved.set(this.key, {rows:field("rows").value, cols:field("cols").value,
                layout:field("layout").value, size:field("tag-size")?.value});
        if (!item) { this.key = ""; return; }
        this.select.value = key;
        const charuco = item.id === "charuco", chess = item.id === "chessboard";
        const min = item.min_dimension ?? (chess ? 2 : charuco ? 3 : 1);
        if (charuco) {
            const layouts = item.layouts ?? [
                {id:0,label:"Auto (even columns)"}, {id:1,label:"Solid black"}, {id:2,label:"White with marker"}
            ];
            const previous = field("layout").value;
            field("layout").replaceChildren(...layouts.map(l => new Option(tr(l.label), l.id)));
            if (layouts.some(l => String(l.id) === previous)) field("layout").value = previous;
        } else if (!chess) {
            field("spacing").max = item.max_spacing ?? 2;
        }
        field("gap-field").hidden = item.id !== "aprilgrid";
        field("layout-field").hidden = !charuco;
        field("row-name").textContent = tr(chess ? "Inner corner rows" : charuco ? "Square rows" : "Tag rows");
        field("col-name").textContent = tr(chess ? "Inner corner columns" : charuco ? "Square columns" : "Tag columns");
        if (this.epipolar) {
            field("board-hint").textContent = tr(chess
                ? "Count inner corners. All corners must be visible in both images."
                : "Partial views are supported. Only matching corner IDs are used.");
        } else {
            field("tag-size").max = item.max_size_m ?? 2;
            field("size-name").textContent = tr(charuco ? "Square size (m)" : "Black tag size (m)");
            field("board-guide").textContent = tr(charuco
                ? "Keep the ChArUco board fixed and move the camera slowly across both images at different angles."
                : `Use a ${item.family ?? "Tag36h11"} AprilGrid with a black border of ${item.border ?? 2} cells. Keep the board fixed and rotate the camera slowly to cover the center and corners of both images.`);
            field("board-hint").textContent = tr(charuco
                ? "Count all squares, including the outer ring. Measure the full square edge, not the marker."
                : this.hint);
        }
        for (const id of ["rows", "cols"]) {
            const input = field(id);
            input.min = min;
            if (chess) input.removeAttribute("max");
            else input.max = charuco ? Math.floor((2 * item.max_markers + 1) / min) : item.max_markers;
        }
        if (key === this.key) return;
        this.key = key;
        const saved = this.saved.get(key);
        if (!saved && item.id === "aprilgrid") field("spacing").value = item.default_spacing ?? 0.3;
        field("rows").value = saved?.rows ?? item.default_rows;
        field("cols").value = saved?.cols ?? item.default_cols;
        if (charuco) {
            const layout = field("layout");
            layout.value = saved?.layout ?? layout.options[0]?.value;
            if (layout.selectedIndex < 0 && layout.options.length) layout.selectedIndex = 0;
        }
        if (!this.epipolar) field("tag-size").value = saved?.size ?? (charuco ? "" : field("tag-size").defaultValue);
    }

    restore(status) {
        if (!status.target_type || !["camera", "solving"].includes(status.task)) return;
        const key = status.target_type === "charuco"
            ? "charuco:" + (status.dictionary ?? "DICT_7X7_1000") : status.target_type;
        if (this.options.has(key) && key !== this.key) this.choose(key);
        if (status.camera_model) this.models.value = status.camera_model;
        this.field("rows").value = status.rows;
        this.field("cols").value = status.cols;
        this.field("tag-size").value = status.square_size_m ?? status.tag_size_m;
        if (status.charuco_layout != null) this.field("layout").value = status.charuco_layout;
        if (status.spacing != null) this.field("spacing").value = status.spacing;
    }

    get selected() { return this.options.get(this.key); }

    parameters() {
        const item = this.selected, field = this.field;
        if (!item) throw Error("Unsupported calibration model or board");
        const rows = Number(field("rows").value), cols = Number(field("cols").value);
        const integral = Number.isInteger(rows) && Number.isInteger(cols);
        const params = {target_type:item.id, rows, cols};
        const min = Number(field("rows").min);
        if (item.id === "chessboard") {
            if (!integral || rows < min || cols < min || rows * cols > 2147483647)
                throw Error("Check the chessboard inner corner counts");
            return params;
        }
        const charuco = item.id === "charuco";
        if (charuco) {
            const layout = Number(field("layout").value);
            if (!integral || rows < min || cols < min || field("layout").selectedIndex < 0)
                throw Error("Check the ChArUco parameters");
            const corners = item.min_inner_corners ?? 12;
            if ((rows-1)*(cols-1) < corners)
                throw Error(`ChArUco requires at least ${corners} inner corners`);
            if (cols % 2 && !layout)
                throw Error("Select the top-left square for an odd number of ChArUco columns");
            if (Math.floor((rows*cols + (layout === 1 ? 0 : 1))/2) > item.max_markers)
                throw Error(item.name + " supports up to " + item.max_markers + " markers");
            params.charuco_layout = layout;
            if (item.dictionary) params.dictionary = item.dictionary;
        } else {
            params.spacing = Number(field("spacing").value);
            if (!integral || rows < 1 || cols < 1 || rows*cols < (item.min_markers ?? 2) || rows*cols > item.max_markers ||
                !Number.isFinite(params.spacing) || params.spacing < 0 || params.spacing > (item.max_spacing ?? 2))
                throw Error("Check the AprilGrid parameters");
        }
        if (!this.epipolar) {
            const size = Number(field("tag-size").value);
            if (!(size > 0 && size <= (item.max_size_m ?? 2)))
                throw Error(charuco ? "Check the ChArUco parameters" : "Check the AprilGrid parameters");
            params[charuco ? "square_size_m" : "tag_size_m"] = size;
            params.camera_model = this.models.value;
        }
        return params;
    }
};
