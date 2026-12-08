(() => {
    const el = id => document.getElementById(id);
    const canvas = el("model");
    const clipSelect = el("clip");
    const poseSelect = el("pose");
    const play = el("play");
    const reference = el("reference");
    const error = el("error");
    const data = window.silencerData;
    const gl = canvas.getContext("webgl", {alpha: true, antialias: true, preserveDrawingBuffer: true});
    const fail = message => {
        error.hidden = false;
        error.textContent = message;
    };
    if (!gl || !data?.clips?.length) {
        fail("The viewer needs WebGL and its Silencer data files.");
        return;
    }

    const vertex = `
        attribute vec3 position;
        attribute vec3 color;
        uniform vec3 right;
        uniform vec3 up;
        uniform vec3 viewDirection;
        uniform vec2 zoom;
        uniform float voxelStep;
        varying vec3 shade;
        void main() {
            vec3 p = position * voxelStep - vec3(0.0, 0.0, 45.0);
            gl_Position = vec4(dot(p, right) * zoom.x, dot(p, up) * zoom.y,
                               -dot(p, viewDirection) / 180.0, 1.0);
            shade = color / 255.0;
        }`;
    const fragment = `
        precision mediump float;
        varying vec3 shade;
        void main() { gl_FragColor = vec4(shade, 1.0); }`;

    function shader(type, text) {
        const object = gl.createShader(type);
        gl.shaderSource(object, text);
        gl.compileShader(object);
        if (!gl.getShaderParameter(object, gl.COMPILE_STATUS)) throw new Error(gl.getShaderInfoLog(object));
        return object;
    }

    try {
        const program = gl.createProgram();
        gl.attachShader(program, shader(gl.VERTEX_SHADER, vertex));
        gl.attachShader(program, shader(gl.FRAGMENT_SHADER, fragment));
        gl.linkProgram(program);
        if (!gl.getProgramParameter(program, gl.LINK_STATUS)) throw new Error(gl.getProgramInfoLog(program));
        gl.useProgram(program);
        const attributes = ["position", "color"].map(name => gl.getAttribLocation(program, name));
        const projection = ["right", "up", "viewDirection", "zoom"].map(name => gl.getUniformLocation(program, name));
        attributes.forEach(attribute => gl.enableVertexAttribArray(attribute));
        gl.uniform1f(gl.getUniformLocation(program, "voxelStep"), data.step / 2);
        gl.clearColor(0, 0, 0, 0);
        gl.enable(gl.DEPTH_TEST);

        const pages = window.silencerPages = [];
        const loading = new Set();
        function getPose(id) {
            const page = Math.floor(id / data.pageSize);
            if (pages[page]) return pages[page][id % data.pageSize];
            if (!loading.has(page)) {
                loading.add(page);
                const script = document.createElement("script");
                script.src = "Viewer%20Poses/" + page + ".js";
                script.onload = () => {
                    script.remove();
                    requestDraw();
                };
                script.onerror = () => fail("Could not load the selected pose. Keep the Viewer Poses folder beside this page.");
                document.head.append(script);
            }
            return null;
        }

        const buffers = new Map();
        const order = [[0, 1, 2, 0, 2, 3], [0, 2, 1, 0, 3, 2]];
        const cornerU = [-1, 1, 1, -1], cornerV = [-1, -1, 1, 1];
        function mesh(id, record) {
            const loaded = buffers.get(id);
            if (loaded) {
                buffers.delete(id);
                buffers.set(id, loaded);
                return loaded;
            }
            const bytes = Uint8Array.from(atob(record.data), char => char.charCodeAt(0));
            const binary = new DataView(bytes.buffer);
            const faces = binary.getUint32(0, true);
            const directionCount = bytes[4] & 0x7f;
            const mirroredViews = bytes[4] & 0x80 ? binary.getUint16(11, true) : 0;
            const layout = (mirroredViews ? 13 : 11) + 2 * directionCount;
            const origin = [5, 7, 9].map(offset => binary.getInt16(offset, true));
            const vertices = new Int16Array(faces * 36);
            let dest = 0;
            for (let face = 0; face < faces; ++face) {
                const begin = layout + face * 5;
                const side = bytes[begin + 3], axis = side >> 1;
                const u = (axis + 1) % 3, v = (axis + 2) % 3;
                const color = bytes[begin + 4] * 3;
                const center = origin.map((offset, i) => 2 * (binary.getInt8(begin + i) + offset));
                center[axis] += side % 2 ? -1 : 1;
                for (const i of order[side % 2]) {
                    center[u] += cornerU[i];
                    center[v] += cornerV[i];
                    vertices.set(center, dest);
                    vertices[dest + 3] = data.palette[color];
                    vertices[dest + 4] = data.palette[color + 1];
                    vertices[dest + 5] = data.palette[color + 2];
                    dest += 6;
                    center[u] -= cornerU[i];
                    center[v] -= cornerV[i];
                }
            }
            const model = {count: faces * 6, buffer: gl.createBuffer(), mirroredViews};
            gl.bindBuffer(gl.ARRAY_BUFFER, model.buffer);
            gl.bufferData(gl.ARRAY_BUFFER, vertices, gl.STATIC_DRAW);
            buffers.set(id, model);
            if (buffers.size > 16) {
                const first = buffers.keys().next().value;
                gl.deleteBuffer(buffers.get(first).buffer);
                buffers.delete(first);
            }
            return model;
        }

        const compass = ["N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE", "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW"];
        const angleList = el("angles");
        const tau = Math.PI * 2, spriteScale = 2.5;
        const initialYaw = -Math.PI / 4;
        let yaw = initialYaw, pitch = data.pitch, zoom = 1;
        let orbitDirection = 4;
        let clip, phase = 0, playing = false, frame = 0, lastFrame = 0;
        let priorId = -1, priorDirection = -1, angles = [];
        for (const [index, animation] of data.clips.entries()) {
            clipSelect.add(new Option(animation.name, index));
        }

        function requestDraw() {
            if (!frame) frame = requestAnimationFrame(draw);
        }

        function directionButtons(count) {
            const angleStep = tau / count;
            angles = Array.from({length: count}, (_, index) => {
                const button = document.createElement("button");
                button.type = "button";
                button.textContent = compass[index * 16 / count];
                button.addEventListener("click", () => {
                    yaw = Math.PI / 4 - angleStep * index;
                    pitch = data.pitch;
                    orbitDirection = index * 16 / count;
                    requestDraw();
                });
                return button;
            });
            angleList.replaceChildren(...angles);
        }

        function selectClip() {
            clip = data.clips[Number(clipSelect.value)];
            orbitDirection = ((Math.round((Math.PI / 4 - yaw) * 16 / tau) % 16) + 16) % 16;
            setPlaying(false);
            phase = 0;
            priorId = -1;
            poseSelect.replaceChildren(...clip.poses.map((_, index) =>
                new Option(clip.poses.length === 1 ? clip.name : "Frame " + (index + 1), index)));
            play.disabled = clip.poses.length < 2;
            requestDraw();
        }

        function setPlaying(active) {
            playing = active;
            play.setAttribute("aria-pressed", String(active));
            play.textContent = active ? "Pause" : "Play";
            if (active) lastFrame = performance.now();
            requestDraw();
        }

        function updatePlayback(now) {
            if (!playing || now - lastFrame < Math.max(33, clip.ticks * 1000 / 60)) return;
            const next = (phase + 1) % clip.poses.length;
            if (!next && !clip.loop) {
                setPlaying(false);
                return;
            }
            if (getPose(clip.poses[next])) {
                phase = next;
                poseSelect.value = phase;
                lastFrame = now;
            }
        }

        function draw(now) {
            frame = 0;
            updatePlayback(now);
            const id = clip.poses[phase];
            const pose = getPose(id);
            if (playing) requestDraw();
            if (!pose) return;

            const ratio = Math.min(window.devicePixelRatio || 1, 2);
            const width = Math.max(1, Math.round(canvas.clientWidth * ratio));
            const height = Math.max(1, Math.round(canvas.clientHeight * ratio));
            if (canvas.width !== width || canvas.height !== height) {
                canvas.width = width;
                canvas.height = height;
            }
            gl.viewport(0, 0, width, height);
            gl.clear(gl.COLOR_BUFFER_BIT | gl.DEPTH_BUFFER_BIT);
            if (pose.data) {
                const model = mesh(id, pose);
                gl.bindBuffer(gl.ARRAY_BUFFER, model.buffer);
                attributes.forEach((attribute, i) => gl.vertexAttribPointer(attribute, 3, gl.SHORT, false, 12, i * 6));
                const cy = Math.cos(yaw), sy = Math.sin(yaw);
                const cp = Math.cos(pitch), sp = Math.sin(pitch);
                // Keep the selected pose's handedness during a free orbit.
                const view = Math.round(orbitDirection * pose.references.length / 16) % pose.references.length;
                const mirror = model.mirroredViews & (1 << view) ? -1 : 1;
                const aspect = width / height;
                const scale = 2 * zoom * spriteScale / Math.max(1, Math.min(canvas.clientWidth, canvas.clientHeight));
                gl.uniform3f(projection[0], sy * mirror, -cy, 0);
                gl.uniform3f(projection[1], -cy * sp * mirror, -sy * sp, cp);
                gl.uniform3f(projection[2], cy * cp * mirror, sy * cp, sp);
                gl.uniform2f(projection[3], scale / Math.max(1, aspect), scale * Math.min(1, aspect));
                gl.drawArrays(gl.TRIANGLES, 0, model.count);
                error.hidden = true;
            } else {
                fail("This frame uses the original art in-game.");
            }

            const count = pose.references.length;
            if (angles.length !== count) directionButtons(count);
            const nearest = Math.round((Math.PI / 4 - yaw) * count / tau);
            const direction = ((nearest % count) + count) % count;
            if (id !== priorId || direction !== priorDirection) {
                priorId = id;
                priorDirection = direction;
                const label = compass[direction * 16 / count];
                el("direction").value = label;
                reference.alt = "Original sprite, " + label + ", " + clip.name;
                reference.onload = () => { reference.height = Math.round(reference.naturalHeight * spriteScale); };
                reference.src = "data:image/png;base64," + pose.references[direction];
                angles.forEach((button, i) => button.setAttribute("aria-pressed", String(i === direction)));
            }
        }

        clipSelect.addEventListener("change", selectClip);
        play.addEventListener("click", () => {
            if (!playing && phase + 1 === clip.poses.length) {
                phase = 0;
                poseSelect.value = 0;
            }
            setPlaying(!playing);
        });
        poseSelect.addEventListener("change", () => {
            phase = Number(poseSelect.value);
            setPlaying(false);
        });
        el("reset").addEventListener("click", () => {
            yaw = initialYaw;
            pitch = data.pitch;
            zoom = 1;
            orbitDirection = 4;
            requestDraw();
        });
        const clamp = (value, min, max) => Math.min(max, Math.max(min, value));
        let drag;
        canvas.addEventListener("pointerdown", event => {
            if (event.button !== 0) return;
            drag = {x: event.clientX, y: event.clientY};
            canvas.setPointerCapture(event.pointerId);
        });
        canvas.addEventListener("pointermove", event => {
            if (!drag || !canvas.hasPointerCapture(event.pointerId)) return;
            yaw -= (event.clientX - drag.x) * .012;
            pitch = clamp(pitch + (event.clientY - drag.y) * .011, -1.42, 1.42);
            drag = {x: event.clientX, y: event.clientY};
            requestDraw();
        });
        canvas.addEventListener("lostpointercapture", () => { drag = null; });
        canvas.addEventListener("wheel", event => {
            event.preventDefault();
            zoom = clamp(zoom * Math.exp(-event.deltaY * .001), .5, 3);
            requestDraw();
        }, {passive: false});
        canvas.addEventListener("keydown", event => {
            switch (event.key) {
                case "ArrowLeft": yaw += .15; break;
                case "ArrowRight": yaw -= .15; break;
                case "ArrowUp": pitch = clamp(pitch + .15, -1.42, 1.42); break;
                case "ArrowDown": pitch = clamp(pitch - .15, -1.42, 1.42); break;
                case "+": zoom = clamp(zoom * 1.15, .5, 3); break;
                case "-": zoom = clamp(zoom / 1.15, .5, 3); break;
                default: return;
            }
            event.preventDefault();
            requestDraw();
        });
        new ResizeObserver(requestDraw).observe(canvas);
        selectClip();
    } catch (exception) {
        fail("Could not draw the voxel model. " + exception.message);
    }
})();
