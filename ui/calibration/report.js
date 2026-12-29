/* SPDX-License-Identifier: Apache-2.0 */
(() => {
    "use strict";
    const tr = window.CamBoldI18n.t;
    const root = document.getElementById("report"), colors = ["#65b5ff", "#5ed6a2", "#f5bb61", "#d49bff", "#ff8493", "#85dce8"];
    const number = value => typeof value === "number" && Number.isFinite(value) ?
        (value === 0 ? "0" : Math.abs(value) < .001 || Math.abs(value) >= 1e6 ? value.toExponential(5) : Number(value.toPrecision(7)).toString()) : "—";
    const text = value => Array.isArray(value) ? value.map(number).join(", ") :
        typeof value === "number" ? number(value) : value === true ? "Yes" : value === false ? "No" : value ?? "—";
    const element = (tag, parent, value, className) => {
        const e = document.createElement(tag);
        if (value !== undefined) e.textContent = tag === "pre" ? value : tr(value);
        if (className) e.className = className;
        parent.append(e); return e;
    };
    let redraws = [], observer;
    function card(title, parent = root) {
        const section = element("section", parent, undefined, "card");
        element("h2", section, title); return section;
    }
    function table(parent, rows, headers = ["Item", "Value"]) {
        const t = element("table", element("div", parent, undefined, "scroll"));
        const head = element("tr", element("thead", t));
        headers.forEach(label => element("th", head, label));
        const body = element("tbody", t);
        rows.forEach(row => { const tr = element("tr", body); row.forEach(value => element("td", tr, text(value))); });
    }
    function pre(parent, value) { element("pre", parent, value); }
    function matrix(parent, name, values) {
        element("h3", parent, name);
        pre(parent, (values || []).map(row => row.map(x => typeof x === "number" ? x.toFixed(9).padStart(14) : "—").join(" ")).join("\n"));
    }
    function noise(parent, value) {
        if (!value) return;
        table(parent, [["Accelerometer noise density", value.accelerometer_noise_density, "m/s²/√Hz"],
            ["Gyroscope noise density", value.gyroscope_noise_density, "rad/s/√Hz"],
            ["Accelerometer bias random walk", value.accelerometer_random_walk, "(m/s²)/√s"],
            ["Gyroscope bias random walk", value.gyroscope_random_walk, "(rad/s)/√s"],
            ["Sample rate", value.update_rate > 0 ? value.update_rate : "Not recorded", "Hz"]], ["Noise parameters", "Value", "Unit"]);
        element("p", parent, "Parameters are continuous-time standard-deviation coefficients. At sample interval Δt seconds, per-sample white noise is density / √Δt and bias-increment standard deviation is random walk × √Δt.", "hint");
    }
    function canvas(parent, className, draw) {
        const c = element("canvas", parent, undefined, className);
        const update = () => {
            const w = Math.max(240, c.clientWidth), h = c.clientHeight || 250, ratio = devicePixelRatio || 1;
            c.width = Math.round(w * ratio); c.height = Math.round(h * ratio);
            const ctx = c.getContext("2d"); ctx.scale(ratio, ratio); draw(ctx, w, h, c);
        };
        redraws.push(update); return {c, update};
    }
    function legend(parent, names) {
        const row = element("div", parent, undefined, "legend");
        names.forEach((name, i) => {
            const span = element("span", row), swatch = element("i", span);
            swatch.style.background = colors[i % colors.length]; span.append(document.createTextNode(tr(name)));
        });
    }
    function plot(parent, rows, series, xLabel = "Time (s)", yLabel = "", logarithmic = false) {
        canvas(parent, "plot", (ctx, w, h) => {
            const convert = x => typeof x !== "number" || !Number.isFinite(x) || logarithmic && x <= 0 ? NaN : logarithmic ? Math.log10(x) : x;
            let xmin = Infinity, xmax = -Infinity, ymin = Infinity, ymax = -Infinity;
            for (const row of rows) for (const s of series) {
                const x = convert(row[0]), y = convert(row[s.index]);
                if (Number.isFinite(x) && Number.isFinite(y)) { xmin = Math.min(xmin, x); xmax = Math.max(xmax, x); ymin = Math.min(ymin, y); ymax = Math.max(ymax, y); }
            }
            ctx.font = "11px system-ui"; ctx.fillStyle = "#9aafc7";
            if (!Number.isFinite(xmin)) { ctx.fillText(tr("No valid curve data"), 20, 35); return; }
            if (xmin === xmax) xmax = xmin + 1;
            if (ymin === ymax) { ymin -= .5; ymax += .5; }
            const left = 72, right = w - 18, top = 24, bottom = h - 44;
            const X = x => left + (x - xmin) / (xmax - xmin) * (right - left);
            const Y = y => bottom - (y - ymin) / (ymax - ymin) * (bottom - top);
            for (let i = 0; i <= 4; ++i) {
                const x = xmin + (xmax - xmin) * i / 4, y = ymin + (ymax - ymin) * i / 4;
                ctx.strokeStyle = "#213247"; ctx.beginPath(); ctx.moveTo(left, Y(y)); ctx.lineTo(right, Y(y)); ctx.stroke();
                ctx.fillStyle = "#9aafc7"; ctx.textAlign = "right";
                const tick = value => logarithmic ? Math.pow(10, value).toExponential(1) : Number(value.toPrecision(3)).toString();
                ctx.fillText(tr(tick(y)), left - 8, Y(y) + 4);
                ctx.textAlign = "center"; ctx.fillText(tr(tick(x)), X(x), bottom + 18);
            }
            ctx.textAlign = "left"; ctx.fillText(tr(yLabel), 12, 15);
            ctx.textAlign = "right"; ctx.fillText(tr(xLabel), right, h - 7);
            series.forEach((s, i) => {
                ctx.strokeStyle = colors[i % colors.length]; ctx.lineWidth = 1.4; ctx.beginPath(); let started = false;
                for (const row of rows) {
                    const x = convert(row[0]), y = convert(row[s.index]);
                    if (!Number.isFinite(x) || !Number.isFinite(y)) { started = false; continue; }
                    if (started) ctx.lineTo(X(x), Y(y)); else ctx.moveTo(X(x), Y(y)); started = true;
                }
                ctx.stroke();
            });
        });
        legend(parent, series.map(s => s.name));
    }
    function imagePlot(parent, camera, worst = false) {
        canvas(parent, "image-canvas", (ctx, w, h) => {
            const scale = Math.min((w - 40) / camera.width, (h - 34) / camera.height);
            const ox = (w - camera.width * scale) / 2, oy = 12;
            const X = x => ox + x * scale, Y = y => oy + y * scale;
            if (!worst) {
                const grid = camera.coverage_grid || [], maximum = Math.max(1, ...grid);
                grid.forEach((value, i) => {
                    ctx.fillStyle = value ? `rgba(55,175,134,${.16 + .65 * Math.log1p(value) / Math.log1p(maximum)})` : "#172334";
                    ctx.fillRect(X(i % 16 * camera.width / 16), Y(Math.floor(i / 16) * camera.height / 12), camera.width / 16 * scale - 1, camera.height / 12 * scale - 1);
                });
                ctx.fillStyle = "#77d8bc";
                for (const p of camera.scatter || []) { ctx.beginPath(); ctx.arc(X(p[0]), Y(p[1]), 1.2, 0, 2 * Math.PI); ctx.fill(); }
            } else for (const p of camera.worst_frame?.points || []) {
                ctx.strokeStyle = "#a4aebd"; ctx.beginPath(); ctx.moveTo(X(p[0]), Y(p[1])); ctx.lineTo(X(p[2]), Y(p[3])); ctx.stroke();
                [0, 2].forEach((j, i) => { ctx.strokeStyle = colors[i]; ctx.beginPath(); ctx.arc(X(p[j]), Y(p[j+1]), 2.5, 0, 2*Math.PI); ctx.stroke(); });
            }
            ctx.strokeStyle = "#597089"; ctx.strokeRect(ox, oy, camera.width * scale, camera.height * scale);
            ctx.fillStyle = "#a8b8cb"; ctx.font = "11px system-ui"; ctx.fillText(tr(`${camera.width} × ${camera.height} pixel coordinates`), 12, h - 7);
        });
    }
    function trajectory(parent, rows) {
        let q = [.18, .3, 0, .94], zoom = 1, drag;
        const normalize = a => { const n = Math.hypot(...a) || 1; return a.map(x => x / n); };
        const multiply = (a,b) => [a[3]*b[0]+a[0]*b[3]+a[1]*b[2]-a[2]*b[1], a[3]*b[1]-a[0]*b[2]+a[1]*b[3]+a[2]*b[0], a[3]*b[2]+a[0]*b[1]-a[1]*b[0]+a[2]*b[3], a[3]*b[3]-a[0]*b[0]-a[1]*b[1]-a[2]*b[2]];
        const rotate = p => multiply(multiply(q,[...p,0]),[-q[0],-q[1],-q[2],q[3]]).slice(0,3);
        const groups = ["left","right","imu"], points = rows.flatMap(row => groups.map(key=>row[key])).filter(p => Array.isArray(p) && p.every(Number.isFinite));
        const lo = [0,1,2].map(k=>Math.min(...points.map(p=>p[k]))), hi = [0,1,2].map(k=>Math.max(...points.map(p=>p[k])));
        const center = lo.map((v,k)=>(v+hi[k])/2), span = Math.max(1e-5,...lo.map((v,k)=>hi[k]-v));
        q = normalize(q);
        const {c,update} = canvas(parent,"trajectory",(ctx,w,h)=>{
            if (!points.length) return;
            const project = p => { const v = rotate(p.map((x,k)=>x-center[k])); return [w/2+v[0]*h*.7/span*zoom,h/2-v[1]*h*.7/span*zoom]; };
            groups.forEach((key,i)=>{
                ctx.strokeStyle = colors[i]; ctx.lineWidth = 1.7; ctx.beginPath();
                rows.forEach((row,j)=>{const [x,y]=project(row[key]);if(j)ctx.lineTo(x,y);else ctx.moveTo(x,y);});ctx.stroke();
            });
            ctx.font="12px system-ui";
            for(let k=0;k<3;k++){const p=[0,0,0];p[k]=1;const v=rotate(p);ctx.strokeStyle=colors[k];ctx.beginPath();ctx.moveTo(42,h-45);ctx.lineTo(42+v[0]*28,h-45-v[1]*28);ctx.stroke();ctx.fillStyle=colors[k];ctx.fillText(tr("XYZ"[k]),42+v[0]*36,h-45-v[1]*36);}
        });
        const sphere = e => {const b=c.getBoundingClientRect(),s=Math.min(b.width,b.height)/2,x=(e.clientX-b.left-b.width/2)/s,y=-(e.clientY-b.top-b.height/2)/s,z=Math.sqrt(Math.max(0,1-x*x-y*y));return normalize([x,y,z]);};
        c.onpointerdown=e=>{drag=sphere(e);c.setPointerCapture(e.pointerId);};
        c.onpointermove=e=>{if(!drag)return;const v=sphere(e),cross=[drag[1]*v[2]-drag[2]*v[1],drag[2]*v[0]-drag[0]*v[2],drag[0]*v[1]-drag[1]*v[0]],dot=drag.reduce((s,x,k)=>s+x*v[k],0);if(dot>-.99999)q=normalize(multiply(normalize([...cross,1+dot]),q));drag=v;update();};
        c.onpointerup=c.onpointercancel=c.onlostpointercapture=()=>{drag=null;};
        c.onwheel=e=>{e.preventDefault();zoom=Math.max(.15,Math.min(12,zoom*Math.exp(-e.deltaY*.001)));update();};
        legend(parent,["Left camera","Right camera","IMU"]);element("p",parent,"Drag to rotate; scroll to zoom. The coordinate frame is fixed to the target; distances are in metres.", "note");
    }
    function retainedCamera(camera) {
        if(!camera.inlier_reprojection)return camera;
        // Older reports kept complete inlier statistics, but only a sample
        // of corners and the worst frame selected from all observations.
        // Those fields cannot reconstruct the true retained worst frame.
        return {...camera,reprojection:camera.inlier_reprojection,
            per_frame:camera.per_frame_inliers||[],
            scatter:(camera.scatter||[]).filter(p=>p[4]===true).map(p=>p.slice(0,4)),
            coverage_grid:[],coverage_percent:undefined,worst_frame:undefined,
            monocular_rms_px:undefined,retained_legacy:true};
    }
    function render(r) {
        observer?.disconnect();redraws=[];root.replaceChildren();
        document.getElementById("title").textContent = tr({current:"Current calibration parameters",joint:"Stereo and camera–IMU calibration report",imu:"Static IMU noise calibration report"}[r.kind]);
        const date = new Date(r.created_utc || r.modified_utc || "");
        const dateLabel = Number.isFinite(date.getTime()) && date.getUTCFullYear() >= 2000 ? date.toLocaleString(window.CamBoldI18n.locale) : "No valid timestamp recorded";
        document.getElementById("subtitle").textContent = tr(`${r.created_utc ? "Generated" : "File modified"}：${dateLabel}`);
        if (r.kind === "current") {
            const s=card("IMU noise parameters");noise(s,r.noise);if(r.noise_error)element("p",s,r.noise_error,"warning");
            element("p",root,"Current parameters come directly from the camera YAML. Detailed errors, trajectories and Allan curves are generated when the corresponding calibration stage completes.");
        } else {
            const s=card("Capture and solver summary");
            table(s,[["Capture duration (s)",r.duration_s],["IMU samples",r.imu_samples],...(r.kind==="joint"?[["Valid observation sets",r.frames],["Processed frames",r.processed_frames],["Left / right detections",r.detections],["Dropped IMU samples",r.imu_drops],["Stereo baseline (m)",r.baseline_m],["Solver iterations",r.optimization.iterations],["Initial / final cost",[r.optimization.initial_cost,r.optimization.final_cost]],["Convergence criteria met",r.optimization.converged],["Termination reason",r.optimization.termination]]:[["Sample rate (Hz)",r.frequency_hz]])]);
            noise(card("IMU noise parameters used or estimated"),r.noise);
        }
        if(r.kind==="joint"){
            element("p",root,"Reprojection statistics, curves, coverage and the worst frame use retained corners only. Curves and scatter plots are subsampled for display.","note");
            if(r.stereo_optimization){
                const o=r.stereo_optimization;
                table(card("Joint stereo optimization"),[
                    ["Optimization passes",o.passes],["Optimization time (s)",o.seconds],
                    ["Stereo solver iterations / rejected steps",[o.iterations,o.rejected_steps]],
                    ...(o.termination?[["Convergence criteria met",o.converged],
                        ["Termination reason",({cost_converged:"Cost change converged",iteration_limit:"Iteration limit reached",
                            no_acceptable_step:"No acceptable parameter update"})[o.termination]||o.termination],
                        ["Maximum stereo iterations",o.max_iterations],
                        ["Rejected residual mapping candidates",o.field_rejected_steps]]:[])]);
                plot(card("Stereo optimization cost"),o.cost_history.map((v,i)=>[i,v]),
                    [{name:"Cost",index:1}],"Accepted updates","Cost");
            }
            if(r.statistics_scope==="retained_corners" && r.stereo_epipolar?.after?.count){
                const e=r.stereo_epipolar,b=e.before,a=e.after;
                table(card("Stereo epipolar refinement"),[
                    ["Matched stereo corners",a.count],
                    ["Epipolar angular RMS before / after (mrad)",[b.rms_rad*1000,a.rms_rad*1000]],
                    ["Epipolar angular P95 before / after (mrad)",[b.p95_rad*1000,a.p95_rad*1000]],
                    ["Reprojection RMS before / after (px)",[e.reprojection_rms_before_px,e.reprojection_rms_after_px]]]);
            }
            const target=r.target||{};
            if(target.type==="charuco")
                table(card("ChArUco target"),[["Square rows / columns",[target.rows,target.cols]],["Square size (m)",target.square_size_m],["Dictionary",target.dictionary],
                    ["Top-left square",target.layout_label ?? ["Auto (even columns)","Solid black","White with marker"][target.charuco_layout??0] ?? target.charuco_layout]]);
            else if(!target.type || target.type==="aprilgrid") table(card("AprilGrid target"),[["Tag rows / columns",[target.rows,target.cols]],["Black tag size (metres)",target.tag_size_m],["Gap / black tag size",target.spacing],["Tag family / black border",`${target.family ?? "Tag36h11"} / ${target.border ?? 2}`]]);
            else pre(card("Calibration board"), JSON.stringify(target, null, 2));
            const columns=element("div",root,undefined,"columns");
            for(const source of r.cameras){
                const camera=retainedCamera(source);
                const s=card(camera.id?"Right camera":"Left camera",columns),e=camera.reprojection;
                table(s,[["Model",camera.model],["Resolution",`${camera.width} × ${camera.height}`],
                    [camera.intrinsic_names?.length ? `Intrinsics [${camera.intrinsic_names.join(", ")}]` :
                        camera.model==="kb4" ? "Intrinsics [fx, fy, cx, cy]" :
                        camera.model==="triplesphere" ? "Intrinsics [fx, fy, cx, cy, xi, lambda, alpha]" : "Intrinsics",camera.intrinsics],
                    ["Retained corners",camera.retained_corners??e.count],
                    ["Evaluated frames / corners",[camera.evaluated_frames,e.count]],
                    ...(Number.isFinite(camera.monocular_rms_px)?[["Monocular RMS (px)",camera.monocular_rms_px]]:[]),
                    ["Stereo RMS (px)",camera.stereo_rms_px],["Camera–IMU joint RMS (px)",e.rms],
                    ["Joint error: mean / standard deviation / maximum (px)",[e.mean,e.stddev,e.max]],
                    ...(Number.isFinite(camera.coverage_percent)?[["Grid coverage",`${number(camera.coverage_percent)}%`]]:[])]);
                if(camera.model==="kb4"){
                    table(s,[["KB4 coefficients [k1, k2, k3, k4]",camera.distortion_coeffs]]);
                } else if(camera.model==="triplesphere" && camera.distortion_coeffs?.length===6){
                    table(s,[["Residual distortion [k1, k2, p1, p2]",camera.distortion_coeffs.slice(0,4)],
                        ["Equivalent sensor tilt X / Y (degrees)",camera.distortion_coeffs.slice(4).map(v=>v*180/Math.PI)]]);
                } else if (camera.distortion_coeffs?.length) {
                    const label = camera.distortion_names?.length
                        ? `Distortion coefficients [${camera.distortion_names.join(", ")}]` : "Distortion coefficients";
                    table(s, [[label,camera.distortion_coeffs]]);
                }
                element("h3",s,camera.retained_legacy?"Retained corner coverage (sampled)":"Corner coverage");imagePlot(s,camera);
                element("h3",s,"Per-frame reprojection error");plot(s,camera.per_frame,[{name:"RMS",index:1},{name:"Maximum",index:2}],"Time (s)","Pixels");
                element("h3",s,"Corners and projections in the worst frame");
                if(camera.worst_frame){
                    imagePlot(s,camera,true);legend(s,["Detected","Projected"]);
                    element("p",s,`Frame ${camera.worst_frame.sequence}, maximum error ${number(camera.worst_frame.maximum_px)} px. The plot shows pixel coordinates.`,"note");
                } else element("p",s,"This report does not contain the complete retained corners for the worst frame. Run calibration again to generate this view.","note");
                matrix(s,"T_cam0_cam: this camera → left camera",camera.T_cam0_cam);
                matrix(s,"T_cam_imu: IMU → this camera",camera.T_cam_imu);
            }
            trajectory(card("Capture trajectory after joint optimization"),r.trajectory);
            const imu=r.imu,s=card("Camera–IMU parameters and excitation");
            if(Number.isInteger(imu.translation_rank)) {
                table(s,[["Local translation observability",imu.translation_rank<0?"Not evaluated":imu.translation_observable?"All three directions observable":"Some directions unobservable"],["Translation information matrix rank",imu.translation_rank<0?null:`${imu.translation_rank} / 3`],...(imu.translation_observable?[["Translation information matrix condition number",imu.translation_condition_number],["Translation standard deviation XYZ (m)",imu.translation_std_m]]:[])]);
                element("p",s,"Computed from the final Jacobian after eliminating trajectory, biases and other calibration parameters; excludes solver damping and calibration priors. Standard deviations depend on the noise parameters used.","note");
            }
            table(s,[["Time shift (s)",imu.time_shift_s],["Time convention","t_imu = t_cam + time_shift_s"],["Gyroscope bias (rad/s)",imu.gyro_bias_rad_s],["Accelerometer bias (m/s²)",imu.accel_bias_m_s2],["Gravity (m/s²)",imu.gravity_m_s2],["Accelerometer scale and misalignment",imu.accel_map_coeff],["Gyroscope scale and misalignment",imu.gyro_map_coeff],["Coefficient order","[m00, m11, m22, m01, m02, m12], upper triangular"],["Accelerometer → gyroscope axis alignment (rotation vector, rad)",imu.accel_to_gyro_rotation_rad],["Rotation excitation rank",imu.rotation_rank],["Accumulated rotation span (rad)",imu.rotation_span_rad],["Time-shift primary / secondary peak scores",[imu.time_shift_peak_score,imu.time_shift_secondary_score]],["Secondary-peak time shift (s)",imu.time_shift_secondary_s]]);
            matrix(s,"T_cam0_imu",imu.T_cam0_imu);matrix(s,"T_imu_cam0",imu.T_imu_cam0);
            plot(card("Joint optimization cost"),r.optimization.cost_history.map((v,i)=>[i,v]),[{name:"Cost",index:1}],"Accepted updates","Cost");
            if(Number.isFinite(r.optimization.final_step_ratio)) {
                table(card("Last accepted parameter update"),[["Relative cost decrease",r.optimization.final_relative_cost_drop],["Maximum parameter step / tolerance",r.optimization.final_step_ratio],["Step scale",r.optimization.final_step_scale]]);
            }
            const errors=card("IMU preintegration residual statistics");table(errors,[["Angular velocity",r.gyro_residual.mean,r.gyro_residual.stddev,r.gyro_residual.rms,r.gyro_residual.max,"rad/s"],["Acceleration",r.accel_residual.mean,r.accel_residual.stddev,r.accel_residual.rms,r.accel_residual.max,"m/s²"]],["Residual","Mean","Standard deviation","RMS","Maximum","Unit"]);
            plot(card("Angular velocity residual"),r.residuals,[{name:"Residual norm",index:1}],"Time (s)","rad/s");
            plot(card("Acceleration residual"),r.residuals,[{name:"Residual norm",index:2}],"Time (s)","m/s²");
            plot(card("Noise-normalized residuals"),r.residuals,[{name:"Rotation factor",index:3},{name:"Velocity factor",index:4}],"Time (s)","Dimensionless norm");
            plot(card("Captured gyroscope data"),r.raw_imu,[{name:"X",index:1},{name:"Y",index:2},{name:"Z",index:3}],"Raw IMU time relative to camera origin (s)","rad/s");
            plot(card("Captured accelerometer data"),r.raw_imu,[{name:"X",index:4},{name:"Y",index:5},{name:"Z",index:6}],"Raw IMU time relative to camera origin (s)","m/s²");
            for(const [key,title,unit] of [["gyro_bias","Gyroscope bias over time","rad/s"],["accel_bias","Accelerometer bias over time","m/s²"]])
                plot(card(title),r.trajectory.map(v=>[v.t,...v[key]]),[{name:"X",index:1},{name:"Y",index:2},{name:"Z",index:3}],"Time (s)",unit);
        }
        if(r.kind==="imu"){
            for(const w of r.warnings||[])element("p",root,w,"warning");
            const columns=element("div",root,undefined,"columns");
            (r.axes||[]).forEach((axis,i)=>{
                const s=card(`${i<3?"Gyroscope":"Accelerometer"} ${"XYZ"[i%3]}-axis Allan deviation`,columns);
                plot(s,r.tau_s.map((tau,j)=>[tau,axis.deviation[j],axis.fitted[j]]),[{name:"Measured",index:1},{name:"Fitted",index:2}],"Averaging time τ (s, log)",i<3?"rad/s (log)":"m/s² (log)",true);
                const unit = i < 3 ? "rad/s" : "m/s²";
                table(s,[["Noise density",axis.noise_density,`(${unit})/√Hz`],["Bias random walk",axis.random_walk,`(${unit})/√s`],["Bias instability",axis.bias_instability,unit],["Log-fit RMS",axis.log_fit_rms,"Dimensionless"],["White noise / random walk identified",`${text(axis.white_noise_identified)} / ${text(axis.random_walk_identified)}`,"—"],["Variance polynomial coefficients [c0…c4]",axis.coefficients,"Terms use τ in seconds"]],["Parameter","Value","Unit"]);
            });
            table(card("Valid difference terms at each averaging time"),r.tau_s.map((v,i)=>[v,r.allan_terms[i]]),["τ (s)","Difference terms"]);
        }
        const params=card(r.kind==="current"?"camera_imu_calibration.yaml":"Calibration snapshot when report was generated");pre(params,r.yaml||tr("No parameter snapshot supplied"));
        observer=new ResizeObserver(()=>requestAnimationFrame(()=>redraws.forEach(draw=>draw())));
        observer.observe(root);requestAnimationFrame(()=>redraws.forEach(draw=>draw()));
    }
    window.addEventListener("camboldlanguagechange", () => redraws.forEach(draw => draw()));
    window.addEventListener("message",event=>{
        if(event.source!==parent||event.origin!==location.origin||event.data?.type!=="calibration-report")return;
        try{render(event.data.report);}catch(error){root.replaceChildren();element("p",root,`Could not display report: ${error.message}`,"warning");}
    });
})();
