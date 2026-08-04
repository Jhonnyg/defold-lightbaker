;; Copyright 2026 The Defold Foundation
;; Licensed under the Defold License version 1.0.

(ns editor.lightbaker
  (:require [clojure.java.io :as io]
            [clojure.string :as string]
            [dynamo.graph :as g]
            [editor.build-target :as bt]
            [editor.geom :as geom]
            [editor.gl.pass :as pass]
            [editor.gl.vertex2 :as vtx]
            [editor.localization :as localization]
            [editor.protobuf :as protobuf]
            [editor.render-util :as render-util]
            [editor.resource :as resource]
            [editor.resource-node :as resource-node]
            [editor.scene-shapes :as scene-shapes]
            [editor.types :as types]
            [editor.util :as util]
            [editor.workspace :as workspace]
            [util.defonce :as defonce])
  (:import [com.jogamp.opengl GL2]
           [java.io File]
           [java.nio.file Files]
           [javax.vecmath Point3d]))

(set! *warn-on-reflection* true)

(def ^:private lightmap-desc-cls
  (delay (workspace/load-class!
           "com.defold.lightbaker.proto.LightmapDDF$LightmapDesc")))

(def ^:private probe-volume-desc-cls
  (delay (workspace/load-class!
           "com.defold.lightbaker.proto.ProbeVolumeDDF$ProbeVolumeDesc")))

(def ^:private probe-brick-cls
  (delay (workspace/load-class!
           "com.defold.lightbaker.proto.ProbeVolumeDDF$ProbeBrick")))

(def ^:private supported-format-version 1)

(def ^:private atlas-sizing-options
  [[:atlas-sizing-mode-fixed "Fixed dimensions"]
   [:atlas-sizing-mode-texel-density "Texel density"]])

(def ^:private uv-generation-options
  [[:uv-generation-mode-require-existing "Require existing UV1"]
   [:uv-generation-mode-generate-missing "Generate missing UV1"]
   [:uv-generation-mode-regenerate-all "Regenerate all UV1"]])

(defn- setting-error [node-id pb invalid? message]
  (when invalid?
    (g/->error node-id :pb :fatal pb message {})))

(defn- positive-finite? [value]
  (and (number? value)
       (Double/isFinite (double value))
       (pos? value)))

(defn- non-negative-finite? [value]
  (and (number? value)
       (Double/isFinite (double value))
       (not (neg? value))))

(defn- finite-in-range? [value minimum maximum]
  (and (number? value)
       (Double/isFinite (double value))
       (<= minimum (double value) maximum)))

(defn- produce-settings-errors [node-id pb collection-resource]
  (let [atlas (:atlas pb)
        bake (:bake pb)
        sizing-mode (:sizing-mode atlas)]
    (g/package-errors
      node-id
      (setting-error node-id pb
                     (not= supported-format-version (:format-version pb))
                     (str "Unsupported lightmap format version; expected " supported-format-version "."))
      (setting-error node-id pb
                     (or (nil? collection-resource)
                         (not (resource/exists? collection-resource))
                         (not (string/ends-with? (string/lower-case (or (:collection pb) ""))
                                                 ".collection")))
                     "Collection must reference an existing .collection resource.")
      (setting-error node-id pb
                     (and (= :atlas-sizing-mode-fixed sizing-mode)
                          (not (positive-finite? (:width atlas))))
                     "Atlas width must be greater than zero when using fixed dimensions.")
      (setting-error node-id pb
                     (and (= :atlas-sizing-mode-fixed sizing-mode)
                          (not (positive-finite? (:height atlas))))
                     "Atlas height must be greater than zero when using fixed dimensions.")
      (setting-error node-id pb
                     (and (= :atlas-sizing-mode-texel-density sizing-mode)
                          (not (positive-finite? (:texels-per-world-unit atlas))))
                     "Texels per world unit must be greater than zero.")
      (setting-error node-id pb
                     (and (= :atlas-sizing-mode-texel-density sizing-mode)
                          (not (positive-finite? (:max-width atlas))))
                     "Maximum atlas width must be greater than zero.")
      (setting-error node-id pb
                     (and (= :atlas-sizing-mode-texel-density sizing-mode)
                          (not (positive-finite? (:max-height atlas))))
                     "Maximum atlas height must be greater than zero.")
      (setting-error node-id pb
                     (not (non-negative-finite? (:padding-texels atlas)))
                     "Atlas padding cannot be negative.")
      (setting-error node-id pb
                     (not (positive-finite? (:samples-per-texel bake)))
                     "Samples per texel must be greater than zero.")
      (setting-error node-id pb
                     (not (non-negative-finite? (:max-bounces bake)))
                     "Maximum bounces cannot be negative.")
      (setting-error node-id pb
                     (not (non-negative-finite? (:random-seed bake)))
                     "Random seed cannot be negative.")
      (setting-error node-id pb
                     (not (non-negative-finite? (:denoise-iterations bake)))
                     "Denoise iterations cannot be negative.")
      (setting-error node-id pb
                     (not (non-negative-finite? (:firefly-clamp bake)))
                     "Firefly clamp cannot be negative."))))

(defn- set-form-op [{:keys [node-id]} path value]
  (g/update-property node-id :pb assoc-in path
                     (if (= [:collection] path)
                       (resource/resource->proj-path value)
                       value)))

(defn- clear-form-op [{:keys [node-id]} path]
  (g/update-property node-id :pb
                     (fn [pb]
                       (protobuf/inject-defaults
                         @lightmap-desc-cls
                         (util/dissoc-in pb path)))))

(g/defnk produce-form-data [_node-id pb resource]
  (let [fixed-sizing? (= :atlas-sizing-mode-fixed (get-in pb [:atlas :sizing-mode]))]
    {:navigation false
     :form-ops {:user-data {:node-id _node-id}
                :set set-form-op
                :clear clear-form-op}
     :sections
     [{:title "Lightmap"
       :fields [{:path [:collection]
                 :label "Collection"
                 :type :resource
                 :filter "collection"
                 :help "The collection whose models and light components will be baked."}
                {:path [:uv-generation]
                 :label "UV Generation"
                 :type :choicebox
                 :optional true
                 :options uv-generation-options}]}
      {:title "Atlas"
       :fields [{:path [:atlas :sizing-mode]
                 :label "Sizing"
                 :type :choicebox
                 :optional true
                 :options atlas-sizing-options}
                {:path [:atlas :width]
                 :label "Width"
                 :type :integer
                 :minimum 1
                 :optional true
                 :hidden (not fixed-sizing?)}
                {:path [:atlas :height]
                 :label "Height"
                 :type :integer
                 :minimum 1
                 :optional true
                 :hidden (not fixed-sizing?)}
                {:path [:atlas :texels-per-world-unit]
                 :label "Texels Per World Unit"
                 :type :number
                 :minimum 0.000001
                 :optional true
                 :hidden fixed-sizing?}
                {:path [:atlas :max-width]
                 :label "Maximum Width"
                 :type :integer
                 :minimum 1
                 :optional true
                 :hidden fixed-sizing?}
                {:path [:atlas :max-height]
                 :label "Maximum Height"
                 :type :integer
                 :minimum 1
                 :optional true
                 :hidden fixed-sizing?}
                {:path [:atlas :padding-texels]
                 :label "Padding"
                 :type :integer
                 :minimum 0
                 :optional true}
                {:path [:atlas :max-models-per-atlas]
                 :label "Models Per Atlas"
                 :type :integer
                 :minimum 0
                 :optional true
                 :help "Zero uses one atlas. Positive values split the canonical model list into atlas batches."}]}
      {:title "Bake"
       :fields [{:path [:bake :samples-per-texel]
                 :label "Samples Per Texel"
                 :type :integer
                 :minimum 1
                 :optional true}
                {:path [:bake :max-bounces]
                 :label "Maximum Bounces"
                 :type :integer
                 :minimum 0
                 :optional true}
                {:path [:bake :random-seed]
                 :label "Random Seed"
                 :type :integer
                 :minimum 0
                 :optional true}
                {:path [:bake :denoise-iterations]
                 :label "Denoise Iterations"
                 :type :integer
                 :minimum 0
                 :optional true
                 :help "Zero disables denoising. Positive values enable OIDN and set fallback filter passes."}
                {:path [:bake :firefly-clamp]
                 :label "Firefly Clamp"
                 :type :number
                 :minimum 0.0
                 :optional true
                 :help "Clamp bright samples to reduce fireflies. Set to zero to disable."}]}]
     :values (assoc (into {}
                          (map (fn [path] [path (get-in pb path)]))
                          [[:collection]
                           [:uv-generation]
                           [:atlas :sizing-mode]
                           [:atlas :width]
                           [:atlas :height]
                           [:atlas :texels-per-world-unit]
                           [:atlas :max-width]
                           [:atlas :max-height]
                           [:atlas :padding-texels]
                           [:atlas :max-models-per-atlas]
                           [:bake :samples-per-texel]
                           [:bake :max-bounces]
                           [:bake :random-seed]
                           [:bake :denoise-iterations]
                           [:bake :firefly-clamp]])
                    [:collection] (workspace/resolve-resource resource (:collection pb)))}))

(g/defnk produce-save-value [pb]
  (protobuf/clear-defaults @lightmap-desc-cls pb))

(g/defnode LightmapNode
  (inherits resource-node/ResourceNode)

  ;; Keeping the complete protobuf map in one hidden property means form edits
  ;; preserve component filters and material overrides that are still edited in
  ;; the text view.
  (property pb g/Any
            (dynamic visible (g/constantly false)))

  (output form-data g/Any :cached produce-form-data)
  (output own-build-errors g/Any
          (g/fnk [_node-id pb resource]
            (produce-settings-errors
              _node-id
              pb
              (workspace/resolve-resource resource (:collection pb)))))
  (output save-value g/Any :cached produce-save-value))

(defn- load-lightmap [_project self _resource pb-map-without-defaults]
  (g/set-property self :pb
                  (protobuf/inject-defaults
                    @lightmap-desc-cls
                    pb-map-without-defaults)))

;; ---------------------------------------------------------------------------
;; Probe-volume authoring, build bridge, and scene diagnostics (PV-040–PV-045)
;; ---------------------------------------------------------------------------

(def ^:private probe-preview-direction-options
  [[:probe-preview-direction-ambient "Ambient intensity"]
   [:probe-preview-direction-positive-x "+X normal"]
   [:probe-preview-direction-positive-y "+Y normal"]
   [:probe-preview-direction-positive-z "+Z normal"]
   [:probe-preview-direction-negative-x "-X normal"]
   [:probe-preview-direction-negative-y "-Y normal"]
   [:probe-preview-direction-negative-z "-Z normal"]
   [:probe-preview-direction-custom "Custom normal"]])

(def ^:private probe-outside-mode-options
  [[:probe-outside-volume-mode-fallback "Fallback irradiance"]
   [:probe-outside-volume-mode-clamp-to-edge "Clamp to edge"]])

(defn- assoc-form-value [pb path value]
  (if (integer? (peek path))
    (let [parent (pop path)
          index (peek path)
          values (vec (take (inc index)
                            (concat (or (get-in pb parent) []) (repeat 0.0))))]
      (assoc-in pb parent (assoc values index value)))
    (assoc-in pb path value)))

(defn- set-probe-form-op [{:keys [node-id]} path value]
  (g/update-property node-id :pb assoc-form-value path
                     (if (= [:collection] path)
                       (resource/resource->proj-path value)
                       value)))

(defn- clear-probe-form-op [{:keys [node-id]} path]
  (g/update-property node-id :pb
                     (fn [pb]
                       (protobuf/inject-defaults
                         @probe-volume-desc-cls
                         (util/dissoc-in pb path)))))

(defn- probe-grid-info [pb]
  (let [settings (:settings pb)
        source-min (mapv double (:bounds-min settings))
        source-max (mapv double (:bounds-max settings))
        margin (double (:boundary-margin settings 0.0))
        bounds-min (mapv #(+ ^double % margin) source-min)
        bounds-max (mapv #(- ^double % margin) source-max)
        explicit-grid [(:grid-x settings 0) (:grid-y settings 0) (:grid-z settings 0)]
        spacing (double (:cell-spacing settings 0.0))
        grid (cond
               (every? pos? explicit-grid)
               (mapv long explicit-grid)

               (pos? spacing)
               (mapv (fn [^double minimum ^double maximum]
                       (long (inc (Math/ceil (/ (- maximum minimum) spacing)))))
                     bounds-min bounds-max)

               :else
               [0 0 0])
        axis-spacing (mapv (fn [^double minimum ^double maximum ^long count]
                             (if (> count 1)
                               (/ (- maximum minimum) (dec count))
                               0.0))
                           bounds-min bounds-max grid)
        probe-count (reduce * 1 grid)
        brick-count (long (Math/ceil (/ (double (grid 2)) 4.0)))
        runtime-bytes (+ 128 (* brick-count 64) (* probe-count 64))]
    {:bounds-min bounds-min
     :bounds-max bounds-max
     :grid grid
     :spacing axis-spacing
     :probe-count probe-count
     :brick-count brick-count
     :runtime-bytes runtime-bytes}))

(defn- finite-vector? [values count]
  (and (= count (clojure.core/count values))
       (every? #(and (number? %) (Double/isFinite (double %))) values)))

(defn- produce-probe-settings-errors [node-id pb collection-resource]
  (let [settings (:settings pb)
        editor (:editor pb)
        bounds-min (:bounds-min settings)
        bounds-max (:bounds-max settings)
        grid [(:grid-x settings) (:grid-y settings) (:grid-z settings)]
        any-grid? (some pos? grid)
        all-grid? (every? pos? grid)
        spacing (:cell-spacing settings)
        runtime (:runtime pb)
        fallback (:fallback-irradiance runtime)
        custom-normal (:preview-normal editor)
        receiver-position (:receiver-preview-position editor)]
    (g/package-errors
      node-id
      (setting-error node-id pb
                     (not= supported-format-version (:format-version pb))
                     (str "Unsupported probe-volume format version; expected " supported-format-version "."))
      (setting-error node-id pb
                     (or (nil? collection-resource)
                         (not (resource/exists? collection-resource))
                         (not (string/ends-with? (string/lower-case (or (:collection pb) ""))
                                                 ".collection")))
                     "Collection must reference an existing .collection resource.")
      (setting-error node-id pb
                     (or (not (finite-vector? bounds-min 3))
                         (not (finite-vector? bounds-max 3))
                         (some false? (map < bounds-min bounds-max)))
                     "Bounds must contain finite XYZ values with positive extent.")
      (setting-error node-id pb
                     (or (and any-grid? (not all-grid?))
                         (= all-grid? (positive-finite? spacing)))
                     "Specify either all three grid dimensions or one positive cell spacing.")
      (setting-error node-id pb
                     (not (positive-finite? (:samples-per-probe settings)))
                     "Samples per probe must be greater than zero.")
      (setting-error node-id pb
                     (not (non-negative-finite? (:max-bounces settings)))
                     "Maximum bounces cannot be negative.")
      (setting-error node-id pb
                     (not (non-negative-finite? (:boundary-margin settings)))
                     "Boundary margin cannot be negative.")
      (setting-error node-id pb
                     (and (finite-vector? bounds-min 3)
                          (finite-vector? bounds-max 3)
                          (non-negative-finite? (:boundary-margin settings))
                          (some #(<= (double %) (* 2.0 (:boundary-margin settings)))
                                (map - bounds-max bounds-min)))
                     "Boundary margin must leave positive extent on every axis.")
      (setting-error node-id pb
                     (not (non-negative-finite? (:firefly-clamp settings)))
                     "Firefly clamp cannot be negative.")
      (setting-error node-id pb
                     (not (non-negative-finite? (:minimum-clearance settings)))
                     "Minimum clearance cannot be negative.")
      (setting-error node-id pb
                     (< (:classification-rays settings) 8)
                     "Classification rays must be at least eight.")
      (setting-error node-id pb
                     (not (finite-in-range? (:backface-threshold settings) 0.5 1.0))
                     "Backface threshold must be between 0.5 and 1.0.")
      (setting-error node-id pb
                     (not (non-negative-finite? (:max-relocation-distance settings)))
                     "Maximum relocation distance cannot be negative.")
      (setting-error node-id pb
                     (< (:relocation-attempts settings) 1)
                     "Relocation attempts must be at least one.")
      (setting-error node-id pb
                     (not (finite-in-range? (:filter-strength settings) 0.0 1.0))
                     "Filter strength must be between zero and one.")
      (setting-error node-id pb
                     (not (non-negative-finite? (:variance-warning-threshold settings)))
                     "Variance warning threshold cannot be negative.")
      (setting-error node-id pb
                     (or (not (#{0 3} (count fallback)))
                         (some #(not (non-negative-finite? %)) fallback))
                     "Fallback irradiance must be empty or three finite, non-negative values.")
      (setting-error node-id pb
                     (not (non-negative-finite? (:intensity runtime)))
                     "Runtime intensity cannot be negative.")
      (setting-error node-id pb
                     (and (= :probe-preview-direction-custom (:preview-direction editor))
                          (or (not (finite-vector? custom-normal 3))
                              (< (reduce + (map #(* (double %) (double %)) custom-normal)) 1.0e-12)))
                     "Custom preview normal must be a finite, non-zero XYZ vector.")
      (setting-error node-id pb
                     (and (seq receiver-position)
                          (not (finite-vector? receiver-position 3)))
                     "Receiver preview position must contain three finite XYZ values.")
      (setting-error node-id pb
                     (not (non-negative-finite? (:probe-point-size editor)))
                     "Probe diagnostic point size cannot be negative.")
      (setting-error node-id pb
                     (not (non-negative-finite? (:receiver-point-size editor)))
                     "Receiver preview point size cannot be negative."))))

(defn- vector-fields [path-prefix label-prefix]
  (mapv (fn [index axis]
          {:path (conj path-prefix index)
           :label (str label-prefix " " axis)
           :type :number})
        (range 3) ["X" "Y" "Z"]))

(g/defnk produce-probe-form-data [_node-id pb resource]
  (let [{:keys [probe-count brick-count runtime-bytes]} (probe-grid-info pb)
        metrics (format "%s probes in %s bricks; estimated runtime memory %.1f KiB."
                        probe-count brick-count (/ runtime-bytes 1024.0))
        custom-normal? (= :probe-preview-direction-custom
                          (get-in pb [:editor :preview-direction]))
        value-paths (concat
                      [[:collection]]
                      (map #(vector :settings :bounds-min %) (range 3))
                      (map #(vector :settings :bounds-max %) (range 3))
                      [[:settings :grid-x] [:settings :grid-y] [:settings :grid-z]
                       [:settings :cell-spacing] [:settings :boundary-margin]
                       [:settings :samples-per-probe] [:settings :max-bounces]
                       [:settings :random-seed] [:settings :firefly-clamp]
                       [:settings :minimum-clearance] [:settings :classification-rays]
                       [:settings :backface-threshold] [:settings :relocate-obstructed]
                       [:settings :max-relocation-distance] [:settings :relocation-attempts]
                       [:settings :repair-iterations] [:settings :filter-iterations]
                       [:settings :filter-strength] [:settings :variance-warning-threshold]
                       [:include-component-paths] [:exclude-component-paths]]
                      (map #(vector :runtime :fallback-irradiance %) (range 3))
                      [[:runtime :intensity] [:runtime :outside-volume-mode]
                       [:editor :show-bounds] [:editor :show-grid]
                       [:editor :show-probe-diagnostics] [:editor :preview-direction]]
                      (map #(vector :editor :preview-normal %) (range 3))
                      (map #(vector :editor :receiver-preview-position %) (range 3))
                      [[:editor :probe-point-size] [:editor :receiver-point-size]])]
    {:navigation false
     :form-ops {:user-data {:node-id _node-id}
                :set set-probe-form-op
                :clear clear-probe-form-op}
     :sections
     [{:title "Probe Volume"
       :fields [{:path [:collection]
                 :label "Collection"
                 :type :resource
                 :filter "collection"
                 :help "Static contributors and Defold light components are discovered from this collection."}]}
      {:title "Bounds and Density"
       :fields (vec (concat
                      (vector-fields [:settings :bounds-min] "Minimum")
                      (vector-fields [:settings :bounds-max] "Maximum")
                      [{:path [:settings :grid-x] :label "Grid X" :type :integer :minimum 0
                        :help "Set X/Y/Z to zero and use Cell Spacing, or set all three explicit dimensions."}
                       {:path [:settings :grid-y] :label "Grid Y" :type :integer :minimum 0}
                       {:path [:settings :grid-z] :label "Grid Z" :type :integer :minimum 0}
                       {:path [:settings :cell-spacing] :label "Cell Spacing" :type :number :minimum 0.0}
                       {:path [:settings :boundary-margin] :label "Boundary Margin" :type :number :minimum 0.0
                        :help metrics}]))}
      {:title "Transport"
       :fields [{:path [:settings :samples-per-probe] :label "Samples Per Probe" :type :integer :minimum 1}
                {:path [:settings :max-bounces] :label "Maximum Bounces" :type :integer :minimum 0}
                {:path [:settings :random-seed] :label "Random Seed" :type :integer :minimum 0}
                {:path [:settings :firefly-clamp] :label "Firefly Clamp" :type :number :minimum 0.0}]}
      {:title "Placement and Filtering"
       :fields [{:path [:settings :minimum-clearance] :label "Minimum Clearance" :type :number :minimum 0.0}
                {:path [:settings :classification-rays] :label "Classification Rays" :type :integer :minimum 8}
                {:path [:settings :backface-threshold] :label "Backface Threshold" :type :number :minimum 0.5 :maximum 1.0}
                {:path [:settings :relocate-obstructed] :label "Relocate Obstructed" :type :boolean}
                {:path [:settings :max-relocation-distance] :label "Maximum Relocation" :type :number :minimum 0.0}
                {:path [:settings :relocation-attempts] :label "Relocation Attempts" :type :integer :minimum 1}
                {:path [:settings :repair-iterations] :label "Repair Iterations" :type :integer :minimum 0}
                {:path [:settings :filter-iterations] :label "Filter Iterations" :type :integer :minimum 0}
                {:path [:settings :filter-strength] :label "Filter Strength" :type :number :minimum 0.0 :maximum 1.0}
                {:path [:settings :variance-warning-threshold] :label "Variance Warning" :type :number :minimum 0.0}]}
      {:title "Contributors"
       :fields [{:path [:include-component-paths] :label "Include Paths" :type :list
                 :element {:type :string :default "/**#model"}}
                {:path [:exclude-component-paths] :label "Exclude Paths" :type :list
                 :element {:type :string :default "/dynamic/**"}}]}
      {:title "Runtime"
       :fields (vec (concat
                      (vector-fields [:runtime :fallback-irradiance] "Fallback")
                      [{:path [:runtime :intensity] :label "Intensity" :type :number :minimum 0.0}
                       {:path [:runtime :outside-volume-mode] :label "Outside Volume" :type :choicebox
                        :options probe-outside-mode-options}]))}
      {:title "Editor Preview"
       :fields (vec (concat
                      [{:path [:editor :show-bounds] :label "Show Bounds" :type :boolean}
                       {:path [:editor :show-grid] :label "Show Grid" :type :boolean}
                       {:path [:editor :show-probe-diagnostics] :label "Show Probe Diagnostics" :type :boolean}
                       {:path [:editor :preview-direction] :label "Irradiance Direction" :type :choicebox
                        :options probe-preview-direction-options}]
                      (map #(assoc % :hidden (not custom-normal?))
                           (vector-fields [:editor :preview-normal] "Custom Normal"))
                      (vector-fields [:editor :receiver-preview-position] "Receiver")
                      [{:path [:editor :probe-point-size] :label "Probe Point Size" :type :number :minimum 0.0}
                       {:path [:editor :receiver-point-size] :label "Receiver Point Size" :type :number :minimum 0.0
                        :help "Move the receiver XYZ values to inspect interpolation; rebake to refresh the report and preview image."}]))}]
     :values (assoc (into {} (map (fn [path] [path (get-in pb path)])) value-paths)
                    [:collection] (workspace/resolve-resource resource (:collection pb)))}))

(g/defnk produce-probe-save-value [pb]
  (protobuf/clear-defaults @probe-volume-desc-cls pb))

(defonce/record DerivedProbeResource [source derived-path build-ext]
  resource/Resource
  (children [_] nil)
  (ext [_] (resource/ext source))
  (resource-type [_] (assoc (resource/resource-type source) :build-ext build-ext))
  (source-type [_] (resource/source-type source))
  (exists? [_] true)
  (read-only? [_] true)
  (symlink? [_] false)
  (path [_] derived-path)
  (abs-path [_] (.getAbsolutePath (io/file (workspace/project-directory (resource/workspace source)) derived-path)))
  (proj-path [_] (str "/" derived-path))
  (resource-name [_] (.getName (io/file derived-path)))
  (workspace [_] (resource/workspace source))
  (resource-hash [_] (hash [(resource/resource-hash source) derived-path build-ext]))
  (openable? [_] false)
  (editable? [_] false)
  (loaded? [_] false)

  io/IOFactory
  (make-input-stream [_ _opts] (io/input-stream source))
  (make-reader [_ _opts] (io/reader source))
  (make-output-stream [_ _opts] (throw (UnsupportedOperationException.)))
  (make-writer [_ _opts] (throw (UnsupportedOperationException.))))

(defn- derived-brick-resource [source brick-index]
  (let [path (resource/path source)
        stem (subs path 0 (- (count path) (count ".probevolume")))]
    (->DerivedProbeResource source
                            (str stem "_probe_brick_" brick-index ".probevolume")
                            "probebrickc")))

(defn- read-build-bytes [build-resource]
  (let [file (io/file (resource/abs-path build-resource))]
    (when (.isFile file)
      (Files/readAllBytes (.toPath file)))))

(defn- build-prebaked-probe [build-resource _dep-resources {:keys [content]}]
  {:resource build-resource :content content})

(defn- prebaked-target [node-id build-resource content deps]
  (bt/with-content-hash
    (cond-> {:node-id node-id
             :resource build-resource
             :build-fn build-prebaked-probe
             :user-data {:content content}}
            (seq deps) (assoc :deps deps))))

(g/defnk produce-probe-build-targets [_node-id resource pb]
  (try
    (let [{:keys [brick-count]} (probe-grid-info pb)
          volume-resource (workspace/make-build-resource resource)
          brick-resources (mapv #(workspace/make-build-resource
                                   (derived-brick-resource resource %))
                                (range brick-count))
          volume-content (read-build-bytes volume-resource)
          brick-contents (mapv read-build-bytes brick-resources)]
      (if (and volume-content (every? some? brick-contents))
        (let [brick-targets (mapv #(prebaked-target _node-id %1 %2 nil)
                                  brick-resources brick-contents)
              volume-target (prebaked-target _node-id volume-resource volume-content brick-targets)]
          [volume-target])
        (g/map->error
          {:_node-id _node-id
           :_label :build-targets
           :severity :fatal
           :message (str "Probe volume has not been baked for the current grid. "
                         "Right-click " (resource/proj-path resource)
                         " and choose 'Bake Probe Volume', then build again.")})))
    (catch Throwable error
      (g/map->error
        {:_node-id _node-id
         :_label :build-targets
         :severity :fatal
         :message (str "Unable to prepare baked probe volume: " (ex-message error))}))))

(def ^:private probe-state-colors
  {:valid [0.1 0.85 0.2 1.0]
   :relocated [0.0 0.8 1.0 1.0]
   :repaired [0.25 0.4 1.0 1.0]
   :invalid [1.0 0.1 0.25 1.0]
   :high-variance [1.0 0.8 0.05 1.0]})

(defn- baked-probes [resource pb]
  (try
    (let [{:keys [bounds-min spacing grid brick-count]} (probe-grid-info pb)
          threshold (double (get-in pb [:settings :variance-warning-threshold] 0.0))]
      (into []
            (mapcat
              (fn [brick-index]
                (let [build-resource (workspace/make-build-resource
                                       (derived-brick-resource resource brick-index))
                      content (read-build-bytes build-resource)]
                  (when content
                    (let [brick (protobuf/bytes->map-with-defaults @probe-brick-cls content)
                          start-z (:start-z brick)
                          grid-z (:grid-z brick)
                          relocation (partition 3 (:relocation-offsets brick))
                          coefficients (partition 12 (:sh-coefficients brick))
                          validity (:validity brick)
                          initial-validity (:initial-validity brick)
                          variance (:sample-variance brick)]
                      (mapv
                        (fn [local-index]
                          (let [layer-size (* (grid 0) (grid 1))
                                local-z (quot local-index layer-size)
                                in-layer (mod local-index layer-size)
                                y (quot in-layer (grid 0))
                                x (mod in-layer (grid 0))
                                z (+ start-z local-z)
                                nominal (mapv + bounds-min
                                              (mapv * spacing [x y z]))
                                offset (vec (nth relocation local-index))
                                state-value (nth validity local-index)
                                variance-value (double (nth variance local-index 0.0))
                                state (cond
                                        (= 1 state-value) :valid
                                        (= 5 state-value) :relocated
                                        (= 6 state-value) :repaired
                                        :else :invalid)]
                            {:index (+ (* start-z layer-size) local-index)
                             :nominal nominal
                             :position (mapv + nominal offset)
                             :offset offset
                             :coefficients (vec (nth coefficients local-index))
                             :validity state-value
                             :initial-validity (nth initial-validity local-index 0)
                             :variance variance-value
                             :high-variance? (> variance-value threshold)
                             :state state}))
                        (range (* (grid 0) (grid 1) grid-z)))))))
              (range brick-count))))
    (catch Throwable _error
      [])))

(defn- position-vbuf [positions]
  (vtx/flip!
    (reduce (fn [buffer [x y z]]
              (scene-shapes/pos-vtx-put! buffer x y z 0.0))
            (scene-shapes/->pos-vtx (count positions) :static)
            positions)))

(defn- line-vbuf [line-points]
  (position-vbuf line-points))

(defn- grid-lines [{:keys [bounds-min bounds-max grid spacing]}]
  (let [[min-x min-y min-z] bounds-min
        [max-x max-y max-z] bounds-max
        [grid-x grid-y grid-z] grid
        [spacing-x spacing-y spacing-z] spacing]
    (when (<= (+ (* grid-y grid-z) (* grid-x grid-z) (* grid-x grid-y)) 32768)
      (vec
        (concat
          (for [y (range grid-y) z (range grid-z)
                point [[min-x (+ min-y (* spacing-y y)) (+ min-z (* spacing-z z))]
                       [max-x (+ min-y (* spacing-y y)) (+ min-z (* spacing-z z))]]]
            point)
          (for [x (range grid-x) z (range grid-z) point [[(+ min-x (* spacing-x x)) min-y (+ min-z (* spacing-z z))]
                                                          [(+ min-x (* spacing-x x)) max-y (+ min-z (* spacing-z z))]]]
            point)
          (for [x (range grid-x) y (range grid-y) point [[(+ min-x (* spacing-x x)) (+ min-y (* spacing-y y)) min-z]
                                                          [(+ min-x (* spacing-x x)) (+ min-y (* spacing-y y)) max-z]]]
            point))))))

(defn- diagnostic-point-scene [node-id state probes point-size]
  (when (seq probes)
    {:node-id node-id
     :aabb geom/null-aabb
     :renderable {:render-fn scene-shapes/render-points
                  :tags #{:probe-volume :gizmo :outline}
                  :passes [pass/outline]
                  :user-data {:color (probe-state-colors state)
                              :point-size (double point-size)
                              :geometry {:primitive-type GL2/GL_POINTS
                                         :vbuf (position-vbuf (map :position probes))}}}}))

(defn- relocation-line-scene [node-id probes]
  (let [points (mapcat (juxt :nominal :position)
                       (filter #(= :relocated (:state %)) probes))]
    (when (seq points)
      {:node-id node-id
       :aabb geom/null-aabb
       :renderable {:render-fn scene-shapes/render-lines
                    :tags #{:probe-volume :gizmo :outline}
                    :passes [pass/outline]
                    :user-data {:color (probe-state-colors :relocated)
                                :geometry {:primitive-type GL2/GL_LINES
                                           :vbuf (line-vbuf points)}}}})))

(defn- receiver-position [pb grid-info]
  (let [authored (get-in pb [:editor :receiver-preview-position])]
    (if (finite-vector? authored 3)
      (mapv double authored)
      (mapv #(/ (+ %1 %2) 2.0)
            (:bounds-min grid-info) (:bounds-max grid-info)))))

(g/defnk produce-probe-scene [_node-id pb resource]
  (let [{:keys [bounds-min bounds-max] :as grid-info} (probe-grid-info pb)
        aabb (types/->AABB (Point3d. (bounds-min 0) (bounds-min 1) (bounds-min 2))
                           (Point3d. (bounds-max 0) (bounds-max 1) (bounds-max 2)))
        probes (baked-probes resource pb)
        editor-settings (:editor pb)
        point-size (:probe-point-size editor-settings 5.0)
        receiver (receiver-position pb grid-info)
        receiver-vbuf (position-vbuf [receiver])
        lines (when (:show-grid editor-settings) (grid-lines grid-info))
        diagnostic-scenes (when (:show-probe-diagnostics editor-settings)
                            (concat
                              (keep #(diagnostic-point-scene
                                       _node-id % (filterv (fn [probe] (= % (:state probe))) probes) point-size)
                                    [:valid :relocated :repaired :invalid])
                              ;; Render high variance as a smaller yellow center so
                              ;; the underlying validity/relocation color remains visible.
                              (keep identity
                                    [(diagnostic-point-scene
                                       _node-id :high-variance
                                       (filterv :high-variance? probes)
                                       (max 2.0 (* 0.45 point-size)))
                                     (relocation-line-scene _node-id probes)])))]
    {:node-id _node-id
     :aabb aabb
     :renderable {:passes [pass/selection]}
     :children (vec
                 (concat
                   (when (:show-bounds editor-settings)
                     [{:node-id _node-id
                       :aabb aabb
                       :renderable (render-util/make-aabb-outline-renderable #{:probe-volume})}])
                   (when (seq lines)
                     [{:node-id _node-id
                       :aabb aabb
                       :renderable {:render-fn scene-shapes/render-lines
                                    :tags #{:probe-volume :gizmo :outline}
                                    :passes [pass/outline]
                                    :user-data {:color [0.35 0.65 1.0 0.65]
                                                :geometry {:primitive-type GL2/GL_LINES
                                                           :vbuf (line-vbuf lines)}}}}])
                   diagnostic-scenes
                   [{:node-id _node-id
                     :aabb geom/null-aabb
                     :renderable {:render-fn scene-shapes/render-points
                                  :tags #{:probe-volume :gizmo :outline}
                                  :passes [pass/outline]
                                  :user-data {:color [1.0 1.0 1.0 1.0]
                                              :point-size (double (:receiver-point-size editor-settings 11.0))
                                              :geometry {:primitive-type GL2/GL_POINTS
                                                         :vbuf receiver-vbuf}}}}]))}))

(g/defnode ProbeVolumeNode
  (inherits resource-node/ResourceNode)

  (property pb g/Any
            (dynamic visible (g/constantly false)))

  (output form-data g/Any :cached produce-probe-form-data)
  (output own-build-errors g/Any
          (g/fnk [_node-id pb resource]
            (produce-probe-settings-errors
              _node-id pb
              (workspace/resolve-resource resource (:collection pb)))))
  (output save-value g/Any :cached produce-probe-save-value)
  ;; These outputs intentionally read the last explicit Bob bake on every
  ;; evaluation. A probe bake is expensive and must not be hidden inside the
  ;; ordinary Editor build graph.
  (output build-targets g/Any produce-probe-build-targets)
  (output scene g/Any produce-probe-scene))

(defn- load-probe-volume [_project self _resource pb-map-without-defaults]
  (g/set-property self :pb
                  (let [pb (protobuf/inject-defaults
                             @probe-volume-desc-cls
                             pb-map-without-defaults)
                        editor-defaults {:show-bounds true
                                         :show-grid true
                                         :show-probe-diagnostics true
                                         :preview-direction :probe-preview-direction-ambient
                                         :preview-normal [0.0 1.0 0.0]
                                         :probe-point-size 5.0
                                         :receiver-point-size 11.0}]
                    (update pb :editor #(merge editor-defaults %)))))

(defn- register-resource-types [workspace]
  (concat
    (resource-node/register-ddf-resource-type
      workspace
      :ext "lightmap"
      :label "Lightmap"
      :node-type LightmapNode
      :ddf-type @lightmap-desc-cls
      :load-fn load-lightmap
      :icon "icons/32/Icons_21-Light.png"
      :category (localization/message "resource.category.lights")
      :view-types [:cljfx-form-view :text]
      :view-opts {})
    (resource-node/register-ddf-resource-type
      workspace
      :ext "probevolume"
      :build-ext "probevolumec"
      :label "Probe Volume"
      :node-type ProbeVolumeNode
      :ddf-type @probe-volume-desc-cls
      :load-fn load-probe-volume
      :icon "icons/32/Icons_21-Light.png"
      :category (localization/message "resource.category.lights")
      :view-types [:cljfx-form-view :text]
      :view-opts {}
      :tags #{:component}
      :tag-opts {:component {:transform-properties #{}}})))

(fn [workspace]
  (g/transact (register-resource-types workspace)))
