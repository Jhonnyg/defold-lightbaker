;; Copyright 2020-2026 The Defold Foundation
;; Copyright 2014-2020 King
;; Copyright 2009-2014 Ragnar Svensson, Christian Murray
;; Licensed under the Defold License version 1.0 (the "License"); you may not use
;; this file except in compliance with the License.
;;
;; You may obtain a copy of the License, together with FAQs at
;; https://www.defold.com/license
;;
;; Unless required by applicable law or agreed to in writing, software distributed
;; under the License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
;; CONDITIONS OF ANY KIND, either express or implied. See the License for the
;; specific language governing permissions and limitations under the License.

(ns reflection-probes
  (:require [dynamo.graph :as g]
            [editor.camera :as camera]
            [editor.dialogs :as dialogs]
            [editor.disk-availability :as disk-availability]
            [editor.geom :as geom]
            [editor.gl.pass :as pass]
            [editor.handler :as handler]
            [editor.math :as math]
            [editor.protobuf :as protobuf]
            [editor.resource :as resource]
            [editor.resource-node :as resource-node]
            [editor.scene :as scene]
            [editor.scene-tools :as scene-tools]
            [editor.ui :as ui]
            [editor.workspace :as workspace]
            [util.coll :as coll])
  (:import [clojure.lang Reflector]
           [com.jogamp.opengl GL]
           [java.io IOException]
           [javafx.scene.input KeyCode]
           [javax.vecmath AxisAngle4d Matrix4d Point3d Tuple3d Vector3d]))

(set! *warn-on-reflection* true)
(set! *unchecked-math* :warn-on-boxed)

;; The form and the scene edit the same world-space rows. Only the current
;; selection and the uncommitted drag live in the scene view.
(def ^:private axes
  [{:axis :x
    :lower :min-x
    :upper :max-x
    :direction [1 0 0]
    :arrow :move-x
    :rotation [1 0 0 0]
    :color [1.0 0.25 0.18 1.0]}
   {:axis :y
    :lower :min-y
    :upper :max-y
    :direction [0 1 0]
    :arrow :move-y
    :rotation [0 0 1 (/ Math/PI 2)]
    :color [0.35 0.95 0.35 1.0]}
   {:axis :z
    :lower :min-z
    :upper :max-z
    :direction [0 0 1]
    :arrow :move-z
    :rotation [0 1 0 (/ Math/PI -2)]
    :color [0.25 0.55 1.0 1.0]}])

(defn- coordinates [^Tuple3d position]
  [(.x position) (.y position) (.z position)])

(defn- capture [probe]
  (mapv probe [:x :y :z]))

(defn- influence [probe]
  (let [{:keys [custom-influence left right near-z far-z
                min-x max-x min-z max-z fade-x fade-z]}
        probe]
    (if custom-influence
      (assoc probe :min-x left :max-x right :min-z near-z :max-z far-z)
      (assoc probe
        :min-x (- (double min-x) (double fade-x))
        :max-x (+ (double max-x) (double fade-x))
        :min-z (- (double min-z) (double fade-z))
        :max-z (+ (double max-z) (double fade-z))))))

(defn- translate [probe delta]
  (reduce
    (fn move-axis [row [{:keys [axis lower upper]} amount]]
      (let [offset (fn offset [value] (+ (double value) (double amount)))

            keys-to-move
            (case axis
              :x [axis lower upper :left :right]
              :y [axis lower upper]
              :z [axis lower upper :near-z :far-z])]
        (reduce #(update %1 %2 offset) row keys-to-move)))
    probe
    (mapv vector axes delta)))

(defn- at-camera [defaults camera name]
  ;; Orthographic cameras may be thousands of units from the scene.
  (let [position
        (if (= :orthographic (:type camera))
          (camera/camera-focus-point camera)
          (:position camera))

        delta (mapv - (coordinates position) (capture defaults))]
    (translate (assoc defaults :name name) delta)))

(defn- fit-box [probe bounds]
  (reduce
    (fn fit-axis [row [{:keys [axis lower upper]} low high]]
      (let [low (double low)
            high (double high)
            eye (double (axis row))]
        (assoc row
          lower low
          upper high
          axis (if (< low eye high) eye (* 0.5 (+ low high))))))
    probe
    (mapv vector axes (coordinates (:min bounds)) (coordinates (:max bounds)))))

;; Keep a capture strictly inside the box after serialization to float.
(defn- move-handle [probe handle delta whole-box]
  (if (and whole-box (#{:screen :x :y :z} handle))
    (translate probe delta)
    (reduce
      (fn apply-offset [row [{:keys [axis lower upper]} amount]]
        (let [low (double (lower row))
              high (double (upper row))
              eye (double (axis row))
              amount (double amount)
              margin (min 0.001 (* 0.25 (- high low)))]
          (cond
            (= lower handle) (assoc row lower (min (+ low amount) (- eye margin)))
            (= upper handle) (assoc row upper (max (+ high amount) (+ eye margin)))
            (or (= axis handle) (= :screen handle))
            (assoc row axis (max (+ low margin) (min (- high margin) (+ eye amount))))
            :else row)))
      probe
      (mapv vector axes delta))))

;; Use Defold's own manipulator shader and picking pass. The volumes never
;; participate in picking, so scene geometry remains selectable through them.
(def ^:private projection-color [1.0 0.72 0.15 1.0])
(def ^:private influence-color [0.10 0.88 0.96 0.065])
(def ^:private baked-color [0.74 0.24 0.97 1.0])

(defn- box-vertices [{:keys [min-x max-x min-y max-y min-z max-z]} fill]
  (let [points
        [[min-x min-y min-z] [max-x min-y min-z] [max-x max-y min-z] [min-x max-y min-z]
         [min-x min-y max-z] [max-x min-y max-z] [max-x max-y max-z] [min-x max-y max-z]]

        edges [0 1 1 2 2 3 3 0 4 5 5 6 6 7 7 4 0 4 1 5 2 6 3 7]

        faces
        [0 3 2 2 1 0 4 5 6 6 7 4 0 1 5 5 4 0
         3 7 6 6 2 3 0 4 7 7 3 0 1 2 6 6 5 1]]
    (cond-> [[GL/GL_LINES (mapv points edges)]]
      fill (conj [GL/GL_TRIANGLES (mapv points faces)]))))

(def ^:private diamond
  [[GL/GL_TRIANGLES [[-10 0 0] [0 -10 0] [10 0 0] [10 0 0] [0 10 0] [-10 0 0]]]])

(def ^:private square
  [[GL/GL_TRIANGLES [[-6 -6 0] [6 -6 0] [6 6 0] [6 6 0] [-6 6 0] [-6 -6 0]]]])

(defn- manipulator [{:keys [node-id camera viewport inverse-view]} position vertices color selection arrow rotation]
  (let [point (Point3d. (double-array position))
        ;; A newly created perspective capture is exactly at the eye until
        ;; the camera moves. Projecting it there would divide by zero.
        offset (doto (Vector3d. point) (.sub ^Point3d (:position camera)))

        visible
        (or (not selection)
            (= :orthographic (:type camera))
            (> (.dot offset (camera/camera-forward-vector camera)) 1.0e-6))]
    (when visible
      (let [scale
            (if selection (scene-tools/scale-factor camera viewport point) 1.0)

            transform
            (doto (Matrix4d.)
              (.setIdentity)
              (.setScale scale)
              (.setTranslation (Vector3d. point)))

            renderable
            (scene-tools/gen-manip-renderable
              node-id arrow :world geom/NoRotation transform
              (AxisAngle4d. (double-array rotation))
              vertices color inverse-view)]
        (assoc renderable :selection-data selection)))))

(defn- volume [context probe fill color]
  (manipulator context [0 0 0] (box-vertices probe fill) color nil :scale-uniform [1 0 0 0]))

(defn- face-center [probe face]
  (mapv (fn [{:keys [lower upper]}]
          (if (or (= face lower) (= face upper))
            (face probe)
            (* 0.5 (+ (double (lower probe)) (double (upper probe))))))
        axes))

(defn- controls [context index probe]
  (coll/into-> axes []
    (map
      (fn [{:keys [axis lower upper arrow rotation color]}]
        (let [face
              (fn face [key]
                (manipulator context (face-center probe key) square projection-color
                             [index key] :move-screen [1 0 0 0]))]
          [(face lower)
           (face upper)
           (manipulator context (capture probe) (scene-tools/move-arrow-vertex-groups)
                        color [index axis] arrow rotation)])))
    cat))

(g/defnk produce-layout [descriptor collection-path selected drag]
  (when (and (:bake-reflections descriptor)
             (= collection-path (:collection descriptor)))
    (let [rows (:reflection-probes descriptor)
          index (if (get rows selected) selected 0)

          preview
          (if (and drag (= rows (:original drag)))
            (assoc rows index (:preview drag))
            rows)]
      {:rows preview :index index :probe (get preview index)})))

(g/defnk produce-renderables [_node-id camera viewport layout baked]
  (if-not (and layout camera viewport (coll/every? pos? (scene/vp-dims viewport)))
    {}
    (let [{:keys [rows index probe]} layout

          context
          {:node-id _node-id
           :camera camera
           :viewport viewport
           :inverse-view (doto (camera/camera-view-matrix camera) (.invert))}

          captures
          (mapv (fn [i row]
                  (manipulator context (capture row) diamond
                               (if (= index i) projection-color (assoc influence-color 3 1.0))
                               [i :screen] :move-screen [1 0 0 0]))
                (range (count rows)) rows)

          handles
          (coll/into-> (if probe (into captures (controls context index probe)) captures) []
            (remove nil?))

          volumes
          (if probe
            [(volume context (influence probe) true influence-color)
             (volume context probe false projection-color)]
            [])

          ring
          (when baked
            (let [circle (scene-tools/gen-circle 32)]
              (coll/into-> [8 9 10] []
                (mapcat #(scene-tools/vtx-scale [% % %] circle)))))

          markers
          (mapv (fn [row]
                  (manipulator context (capture row) ring baked-color
                               :baked :move-screen [1 0 0 0]))
                baked)]
      {pass/manipulator (coll/into-> markers (into volumes handles) (remove nil?))
       pass/manipulator-selection handles})))

(defn- project-drag [action origin direction handle]
  (let [project
        (if (= :screen handle) math/line-plane-intersection math/project-lines)]
    (project (:world-pos action) (:world-dir action) origin direction)))

(defn- begin-drag! [self action [index handle]]
  (let [rows (:reflection-probes (g/node-value self :descriptor))
        probe (get rows index)

        direction
        (if (= :screen handle)
          (camera/camera-forward-vector (g/node-value self :camera))
          (let [axis
                (coll/first-where
                  (fn [{:keys [axis lower upper]}]
                    (or (= handle axis) (= handle lower) (= handle upper)))
                  axes)]
            (Vector3d. (double-array (:direction axis)))))]
    (when probe
      (let [position
            (if (#{:screen :x :y :z} handle)
              (capture probe)
              (face-center probe handle))

            origin (Point3d. (double-array position))
            start (project-drag action origin direction handle)]
        (when start
          (g/transact
            {:undoable false}
            [(g/set-property self :selected index)
             (g/set-property self :drag
               {:original rows
                :preview probe
                :index index
                :handle handle
                :origin origin
                :direction direction
                :start start
                :whole-box (contains? (:modifiers action) :shift)})]))))))

(defn- save-rows! [node-id label rows]
  (g/transact
    [(g/operation-label label)
     (g/update-property node-id :descriptor assoc :reflection-probes rows)]))

(defn- drag! [self action drag commit]
  (let [{:keys [original index handle origin direction start whole-box]} drag
        point (project-drag action origin direction handle)]
    (when point
      (let [delta (mapv - (coordinates point) (coordinates start))

            probe
            (if (coll/every? zero? delta)
              (original index)
              (move-handle (original index) handle delta whole-box))]
        (if-not commit
          (g/transact {:undoable false} (g/set-property self :drag (assoc drag :preview probe)))
          ;; An undo, reload or form edit during a drag takes precedence.
          (when (and (= original (:reflection-probes (g/node-value self :descriptor)))
                     (not= probe (original index))
                     (not @(g/node-value self :baking))
                     (disk-availability/available?))
            (save-rows! (g/node-feeding-into self :descriptor)
                        "Edit Reflection Probe"
                        (assoc original index probe))))))
    (when commit
      (g/transact {:undoable false} (g/set-property self :drag nil)))))

(defn- finish! [self]
  (let [view (g/node-value self :view)
        native (g/node-value self :native-controller)]
    (g/transact
      {:undoable false}
      [(g/disconnect native :_node-id self :native-controller)
       (g/delete-node self)
       (g/connect native :_node-id view :tool-controller-id)
       (g/connect native :renderables view :tool-renderables)
       (g/connect native :info-text view :tool-info-text)])))

(defn- handle-input [self _input-state action selection-data]
  (let [drag (g/node-value self :drag)
        hit (first (get selection-data self))]
    (cond
      (and (= :key-pressed (:type action)) (= KeyCode/ESCAPE (:key-code action)))
      (do
        (if drag
          (g/transact {:undoable false} (g/set-property self :drag nil))
          ;; Dispatch uses one list of handlers for a whole frame. Detach
          ;; after the queue drains so key release can still reach this node.
          (ui/run-later
            (when (g/node-exists? self)
              (finish! self))))
        nil)

      (and hit (= :mouse-pressed (:type action)) (= :primary (:button action)))
      (do (begin-drag! self action hit) nil)

      (and drag (= :mouse-moved (:type action)))
      (drag! self action drag false)

      (and drag (= :mouse-released (:type action)) (= :primary (:button action)))
      (do (drag! self action drag true) nil)

      :else action)))

(g/defnode ReflectionTool
  (property collection-path g/Str)
  (property baking g/Any)
  (property selected g/Int (default 0))
  (property drag g/Any)
  (property baked g/Any)
  (input view g/NodeID)
  (input native-controller g/NodeID :cascade-delete)
  (input descriptor g/Any)
  (input camera g/Any)
  (input viewport g/Any)
  (output layout g/Any :cached produce-layout)
  (output renderables pass/RenderData :cached produce-renderables)
  (output input-handler Runnable (g/constantly handle-input))
  (output info-text g/Str
          (g/fnk [layout baked drag]
            (let [{:keys [probe index]} layout]
              (str "Reflection probes   "
                   (if probe
                     (str (inc (long index)) "  " (:name probe) "    Drag capture or box face    Shift moves both")
                     "No authored probes")
                   (when baked (str "    Purple = last bake (" (count baked) ")"))
                   (if drag "    Esc to cancel" "    Esc to exit"))))))

(defn- current-tool [view evaluation-context]
  (let [controller (g/node-value view :tool-controller-id evaluation-context)]
    (when (g/node-instance? (:basis evaluation-context) ReflectionTool controller)
      controller)))

(defn- attach! [view node-id baking]
  ;; Temporarily replace the transform handles, keeping camera navigation and
  ;; ordinary scene selection. The view owns both controllers on tab close.
  (let [native (g/node-value view :tool-controller-id)
        selection (g/node-value view :selection-id)
        path (:collection (g/node-value node-id :descriptor))

        result
        (g/transact
          {:undoable false}
          (g/make-nodes [tool [ReflectionTool :collection-path path :baking baking]]
            (g/disconnect native :_node-id view :tool-controller-id)
            (g/disconnect native :renderables view :tool-renderables)
            (g/disconnect native :info-text view :tool-info-text)
            (g/connect native :_node-id tool :native-controller)
            (g/connect tool :_node-id view :tool-controller-id)
            (g/connect view :_node-id tool :view)
            (g/connect node-id :descriptor tool :descriptor)
            (g/connect (scene/view->camera view) :camera tool :camera)
            (g/connect view :viewport tool :viewport)
            (g/connect tool :renderables view :tool-renderables)
            (g/connect tool :info-text view :tool-info-text)
            ;; Handle hits before the selection controller consumes presses.
            (g/disconnect selection :input-handler view :input-handlers)
            (g/connect tool :input-handler view :input-handlers)
            (g/connect selection :input-handler view :input-handlers)))]
    (first (g/tx-nodes-added result))))

(defn- selected-bounds [view evaluation-context]
  ;; :selected-aabb falls back to the entire scene (including GUIs) when
  ;; nothing is selected. Only fit to actual 3D geometry.
  (let [scene (g/node-value view :world-space-scene evaluation-context)

        bounds
        (coll/into-> (coll/vals (:renderables scene)) []
          cat
          (filter #(and (:selected %) (contains? (:tags %) :model)))
          (keep :aabb)
          (remove geom/null-aabb?))]
    (when (coll/not-empty bounds)
      (let [box (reduce geom/aabb-union bounds)]
        (when (coll/every? pos? (coordinates (geom/aabb-extent box)))
          box)))))

(defn- read-baked [node-id]
  (let [path (resource/abs-path (resource-node/resource node-id))

        result
        (Reflector/invokeStaticMethod
          ^Class (workspace/load-class! "com.defold.extension.pipeline.SurfaceGIReflections")
          "readLayout"
          (object-array [path]))]
    (mapv protobuf/pb->map-with-defaults result)))

(defn- edit! [view tool {:keys [node-id action index defaults]}]
  (let [rows (vec (:reflection-probes (g/node-value node-id :descriptor)))
        selected (:index (g/node-value tool :layout))
        probe (get rows selected)]
    (case action
      :select (g/transact {:undoable false} (g/set-property tool :selected index))
      :frame
      (let [camera-id (scene/view->camera view)
            camera (g/node-value camera-id :local-camera)
            viewport (g/node-value view :viewport)
            box (influence probe)

            bounds
            (geom/coords->aabb
              (mapv box [:min-x :min-y :min-z])
              (mapv box [:max-x :max-y :max-z]))]
        (camera/set-camera! camera-id camera (camera/camera-frame-aabb camera viewport bounds) false))
      :baked (g/transact {:undoable false} (g/set-property tool :baked (read-baked node-id)))
      :add
      (when (< (count rows) 8)
        (let [name (str "Probe " (inc (count rows)))
              added (at-camera defaults (g/node-value view :camera) name)]
          (save-rows! node-id "Add Reflection Probe" (conj rows added))
          (g/transact {:undoable false} (g/set-property tool :selected (count rows)))))
      :fit
      (g/with-auto-evaluation-context evaluation-context
        (when-let [bounds (selected-bounds view evaluation-context)]
          (save-rows! node-id "Fit Reflection Box" (assoc rows selected (fit-box probe bounds)))))
      :delete
      (let [remaining
            (into (subvec rows 0 selected) (subvec rows (inc (long selected))))]
        (save-rows! node-id "Delete Reflection Probe" remaining)))))

(handler/defhandler ::edit :workbench
  (active? [app-view user-data evaluation-context]
    (and (:node-id user-data) (scene/active-scene-view app-view evaluation-context)))
  (enabled? [app-view user-data evaluation-context]
    (let [{:keys [node-id action baking]} user-data
          view (scene/active-scene-view app-view evaluation-context)
          tool (current-tool view evaluation-context)

          editing
          (and tool (= node-id (g/node-feeding-into (:basis evaluation-context) tool :descriptor)))]
      (and (not @baking)
           (disk-availability/available?)
           (case action
             :finish editing
             :fit (and editing (selected-bounds view evaluation-context))
             (:delete :frame) editing
             true))))
  (run [app-view user-data localization]
    (let [view (scene/active-scene-view app-view)

          tool
          (g/with-auto-evaluation-context evaluation-context
            (current-tool view evaluation-context))

          node-id (:node-id user-data)
          finish (= :finish (:action user-data))
          reuse (and tool (= node-id (g/node-feeding-into tool :descriptor)))]
      (when (and tool (or finish (not reuse)))
        (finish! tool))
      (when-not finish
        (try
          (edit! view (if reuse tool (attach! view node-id (:baking user-data))) user-data)
          (catch IOException error
            (dialogs/make-info-dialog
              localization
              {:title "Reflection Probes"
               :header "Bake Surface GI to see the last capture positions."
               :content (ex-message error)})))))))

(fn register-reflection-probes! [_workspace])
