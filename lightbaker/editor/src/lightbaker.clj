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

(ns editor.lightbaker
  (:require [clojure.java.io :as io]
            [clojure.string :as string]
            [dynamo.graph :as g]
            [editor.build-target :as bt]
            [editor.defold-project :as project]
            [editor.geom :as geom]
            [editor.gl :as gl]
            [editor.gl.pass :as pass]
            [editor.gl.vertex :as legacy-vtx]
            [editor.gl.vertex2 :as vtx]
            [editor.localization :as localization]
            [editor.protobuf :as protobuf]
            [editor.render-util :as render-util]
            [editor.resource :as resource]
            [editor.resource-node :as resource-node]
            [editor.scene-shapes :as scene-shapes]
            [editor.shaders :as shaders]
            [editor.types :as types]
            [editor.util :as util]
            [editor.workspace :as workspace]
            [util.defonce :as defonce])
  (:import [clojure.lang Reflector]
           [com.jogamp.opengl GL3]
           [java.io File]
           [java.nio.file Files]
           [javax.vecmath Point3d]))

(set! *warn-on-reflection* true)

(def ^:private lightmap-desc-cls
  (delay (workspace/load-class!
           "com.defold.lightbaker.proto.LightmapDDF$LightmapDesc")))

(def ^:private lightmap-cls
  (delay (workspace/load-class!
           "com.defold.lightbaker.proto.LightmapDDF$Lightmap")))

(def ^:private probe-volume-desc-cls
  (delay (workspace/load-class!
           "com.defold.lightbaker.proto.ProbeVolumeDDF$ProbeVolumeDesc")))

(def ^:private probe-volume-cls
  (delay (workspace/load-class!
           "com.defold.lightbaker.proto.ProbeVolumeDDF$ProbeVolume")))

(def ^:private probe-brick-cls
  (delay (workspace/load-class!
           "com.defold.lightbaker.proto.ProbeVolumeDDF$ProbeBrick")))

(def ^:private authoring-class
  (delay (workspace/load-class! "com.defold.extension.pipeline.BakeAuthoring")))

;; The form always edits typed values. The shared converter reads either
;; source version and only writes the current version when an edit is saved.
(defn- convert-descriptor [descriptor-class ^String operation source]
  (let [message (protobuf/map->pb descriptor-class source)

        converted
        (Reflector/invokeStaticMethod
          ^Class @authoring-class
          operation
          (object-array [message]))]
    (protobuf/pb->map-without-defaults converted)))

(defn- read-descriptor [descriptor-class _read-options _resource source]
  (convert-descriptor descriptor-class "read" source))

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
                     "Firefly clamp cannot be negative.")
      (setting-error node-id pb
                     (not (non-negative-finite? (:indirect-intensity bake)))
                     "Indirect intensity cannot be negative.")
      (setting-error node-id pb
                     (not (non-negative-finite? (:indirect-saturation bake)))
                     "Indirect saturation cannot be negative."))))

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
                 :help "Clamp bright samples to reduce fireflies. Set to zero to disable."}
                {:path [:bake :indirect-intensity]
                 :label "Indirect Intensity"
                 :type :number
                 :minimum 0.0
                 :optional true
                 :help "Multiplies diffuse-indirect light only. One is physically based; values above one boost GI without changing direct light."}
                {:path [:bake :indirect-saturation]
                 :label "Indirect Saturation"
                 :type :number
                 :minimum 0.0
                 :optional true
                 :help "Controls color bleeding. Zero is neutral, one is physically based, and values above one exaggerate bounced color."}]}]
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
                           [:bake :firefly-clamp]
                           [:bake :indirect-intensity]
                           [:bake :indirect-saturation]])
                    [:collection] (workspace/resolve-resource resource (:collection pb)))}))

(g/defnk produce-save-value [pb]
  (protobuf/clear-defaults @lightmap-desc-cls pb))

(defn- load-lightmap [_load-opts {self :node-id pb-map-without-defaults :source-value}]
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
          existing (vec (or (get-in pb parent) []))
          value-count (max (count existing) (inc index))
          values (vec (take value-count
                            (concat existing (repeat 0.0))))]
      (assoc-in pb parent (assoc values index value)))
    (assoc-in pb path value)))

(defn- set-probe-form-op [{:keys [node-id]} path value]
  (g/update-property node-id :pb assoc-form-value path
                     (if (= [:collection] path)
                       (resource/resource->proj-path value)
                       value)))

(defn- clear-probe-form-op [{:keys [node-id]} path]
  ;; Number fields backed by repeated protobuf scalars are exposed as indexed
  ;; form paths. The form briefly clears a field before committing its new
  ;; value. Removing that vector element shifts the remaining axes and leaves
  ;; the scene preview with fewer than three values. Preserve the vector shape
  ;; during this transient clear; the following :set operation replaces zero.
  (if (integer? (peek path))
    (g/update-property node-id :pb assoc-form-value path 0.0)
    (g/update-property node-id :pb
                       (fn [pb]
                         (protobuf/inject-defaults
                           @probe-volume-desc-cls
                           (util/dissoc-in pb path))))))

(defn- finite-vector? [values count]
  (and (= count (clojure.core/count values))
       (every? #(and (number? %) (Double/isFinite (double %))) values)))

(defn- probe-grid-info [pb]
  (let [settings (:settings pb)
        source-min-value (:bounds-min settings)
        source-max-value (:bounds-max settings)
        valid-source-bounds? (and (finite-vector? source-min-value 3)
                                  (finite-vector? source-max-value 3))
        source-min (if valid-source-bounds?
                     (mapv double source-min-value)
                     [-0.5 -0.5 -0.5])
        source-max (if valid-source-bounds?
                     (mapv double source-max-value)
                     [0.5 0.5 0.5])
        margin-value (:boundary-margin settings 0.0)
        margin (if (non-negative-finite? margin-value)
                 (double margin-value)
                 0.0)
        candidate-min (mapv #(+ ^double % margin) source-min)
        candidate-max (mapv #(- ^double % margin) source-max)
        valid-inner-bounds? (and valid-source-bounds?
                                 (every? true? (map < candidate-min candidate-max)))
        ;; Invalid and partially edited values are still reported by
        ;; produce-probe-settings-errors. Keep the scene/form metrics alive
        ;; with a harmless unit volume until the edit becomes valid.
        bounds-min (if valid-inner-bounds? candidate-min [-0.5 -0.5 -0.5])
        bounds-max (if valid-inner-bounds? candidate-max [0.5 0.5 0.5])
        explicit-grid (mapv (fn [value]
                              (if (and (number? value) (pos? value))
                                (long value)
                                0))
                            [(:grid-x settings 0)
                             (:grid-y settings 0)
                             (:grid-z settings 0)])
        spacing-value (:cell-spacing settings 0.0)
        spacing (if (positive-finite? spacing-value)
                  (double spacing-value)
                  0.0)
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
        sh-order (get-in pb [:settings :sh-order] 1)
        coefficients-per-probe (* 3 (long (Math/pow (inc sh-order) 2)))
        bytes-per-probe (+ 16 (* 4 coefficients-per-probe))
        sun-size (get pb :sun-shadow-resolution 0)
        runtime-bytes (+ 128 (* brick-count 64) (* probe-count bytes-per-probe) (* 4 sun-size sun-size))]
    {:bounds-min bounds-min
     :bounds-max bounds-max
     :grid grid
     :spacing axis-spacing
     :probe-count probe-count
     :brick-count brick-count
     :runtime-bytes runtime-bytes}))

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
                     (not (#{0 16 32} (get settings :visibility-resolution 0)))
                     "Visibility face size must be 0, 16 or 32.")
      (setting-error node-id pb
                     (not (#{0 128 256 512 1024 2048} (get pb :sun-shadow-resolution 0)))
                     "Sun shadow resolution must be 0, 128, 256, 512, 1024 or 2048.")
      (setting-error node-id pb
                     (not (#{1 2} (:sh-order settings)))
                     "SH order must be 1 (L1) or 2 (L2).")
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
                     (not (non-negative-finite? (:indirect-intensity settings)))
                     "Indirect intensity cannot be negative.")
      (setting-error node-id pb
                     (not (non-negative-finite? (:indirect-saturation settings)))
                     "Indirect saturation cannot be negative.")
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
                       [:settings :sh-order] [:settings :visibility-resolution] [:sun-shadow-resolution]
                       [:settings :samples-per-probe]
                       [:settings :max-bounces] [:settings :exclude-direct-emission]
                       [:settings :random-seed] [:settings :firefly-clamp]
                       [:settings :indirect-intensity]
                       [:settings :indirect-saturation]
                       [:settings :minimum-clearance] [:settings :classification-rays]
                       [:settings :backface-threshold] [:settings :relocate-obstructed]
                       [:settings :max-relocation-distance] [:settings :relocation-attempts]
                       [:settings :repair-iterations] [:settings :filter-iterations]
                       [:settings :filter-strength] [:settings :variance-warning-threshold]
                       [:include-component-paths] [:exclude-component-paths] [:shadow-exclude-component-paths]]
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
       :fields [{:path [:settings :sh-order] :label "SH Order" :type :integer :minimum 1 :maximum 2
                 :help "L1 stores 4 coefficients per color channel and is the portable default. L2 stores 9 for stronger directional fidelity."}
                {:path [:settings :visibility-resolution] :label "Visibility Face Size" :type :integer
                 :help "Choose 0 (disabled), 16 or 32 texels per cube face."}
                {:path [:sun-shadow-resolution] :label "Sun Shadow Resolution" :type :integer :minimum 0 :maximum 2048
                 :help "Use 0 to disable or 128, 256, 512, 1024 or 2048 to bake shadows for moving receivers. Requires one fixed directional light."}
                {:path [:settings :exclude-direct-emission] :label "Exclude Direct Emission" :type :boolean
                 :help "Use when runtime lights supply direct lamp lighting. Reflected mesh emission still contributes to probes."}
                {:path [:settings :samples-per-probe] :label "Samples Per Probe" :type :integer :minimum 1}
                {:path [:settings :max-bounces] :label "Maximum Bounces" :type :integer :minimum 0}
                {:path [:settings :random-seed] :label "Random Seed" :type :integer :minimum 0}
                {:path [:settings :firefly-clamp] :label "Firefly Clamp" :type :number :minimum 0.0}
                {:path [:settings :indirect-intensity] :label "Indirect Intensity" :type :number :minimum 0.0
                 :help "Multiplies baked incident illumination before SH projection. Match the lightmap value for consistent static and dynamic receivers."}
                {:path [:settings :indirect-saturation] :label "Indirect Saturation" :type :number :minimum 0.0
                 :help "Controls baked probe color bleeding. Zero is neutral, one is physically based, and values above one exaggerate it."}]}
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
                 :element {:type :string :default "/dynamic/**"}}
                {:path [:shadow-exclude-component-paths] :label "Exclude From Shadow Casting" :type :list
                 :element {:type :string :default "/sky#model"}}]}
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
                        :options probe-preview-direction-options
                        :help "Selects the surface normal used by the baked 2D preview and report. Scene spheres display the complete directional SH response."}]
                      (map #(assoc % :hidden (not custom-normal?))
                           (vector-fields [:editor :preview-normal] "Custom Normal"))
                      (vector-fields [:editor :receiver-preview-position] "Receiver")
                      [{:path [:editor :probe-point-size] :label "Irradiance Sphere Size" :type :number :minimum 0.0
                        :help "Relative size of the tone-mapped SH spheres; 5 is the default and 0 hides them. Diagnostic state markers remain smaller centers."}
                       {:path [:editor :receiver-point-size] :label "Receiver Sphere Size" :type :number :minimum 0.0
                        :help "Relative size of the white-outlined interpolated receiver sphere. Move its XYZ values to inspect interpolation live."}]))}]
     :values (assoc (into {} (map (fn [path] [path (get-in pb path)])) value-paths)
                    [:collection] (workspace/resolve-resource resource (:collection pb)))}))

(g/defnk produce-probe-save-value [pb]
  (protobuf/clear-defaults @probe-volume-desc-cls pb))

(defonce/record DerivedBuildResource [source derived-path build-ext]
  resource/Resource
  (children [_] nil)
  (ext [_] (resource/ext source))
  (lookup-resource-type [_ editable->type-ext->resource-type]
    (assoc (resource/lookup-resource-type source editable->type-ext->resource-type)
           :build-ext build-ext))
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
    (->DerivedBuildResource source
                            (str stem "_probe_brick_" brick-index ".probevolume")
                            "probebrickc")))

(defn- read-build-bytes [build-resource]
  (let [file (io/file (resource/abs-path build-resource))]
    (when (.isFile file)
      (Files/readAllBytes (.toPath file)))))

(defn- build-prebaked-resource [build-resource _dep-resources {:keys [content]}]
  {:resource build-resource :content content})

(defn- prebaked-target [node-id build-resource content deps]
  (bt/with-content-hash
    (cond-> {:node-id node-id
             :resource build-resource
             :build-fn build-prebaked-resource
             :user-data {:content content}}
            (seq deps) (assoc :deps deps))))

(defn- derived-compiled-resource [source compiled-proj-path build-ext]
  (let [path (string/replace compiled-proj-path #"^/" "")
        suffix (str "." build-ext)]
    (when (string/ends-with? path suffix)
      (->DerivedBuildResource
        source
        (str (subs path 0 (- (count path) (count suffix)))
             "." (resource/ext source))
        build-ext))))

(defn- lightmap-texture-paths [lightmap]
  (let [atlases (:atlases lightmap)]
    (->> (if (seq atlases)
           (map :texture atlases)
           [(:texture lightmap)])
         (filter #(and (string? %) (string/ends-with? % ".texturec")))
         distinct
         vec)))

(g/defnk produce-lightmap-build-targets [_node-id resource]
  (try
    (let [metadata-resource (workspace/make-build-resource resource)
          metadata-content (read-build-bytes metadata-resource)]
      (if-not metadata-content
        (g/map->error
          {:_node-id _node-id
           :_label :build-targets
           :severity :fatal
           :message (str "Lightmap has not been baked. Right-click "
                         (resource/proj-path resource)
                         " and choose 'Bake Lightmaps', then build again.")})
        (let [lightmap (protobuf/bytes->map-with-defaults @lightmap-cls metadata-content)
              texture-paths (lightmap-texture-paths lightmap)
              texture-resources (mapv #(derived-compiled-resource resource % "texturec")
                                      texture-paths)
              texture-build-resources (mapv workspace/make-build-resource texture-resources)
              texture-contents (mapv read-build-bytes texture-build-resources)]
          (if (or (empty? texture-paths)
                  (some nil? texture-resources)
                  (some nil? texture-contents))
            (g/map->error
              {:_node-id _node-id
               :_label :build-targets
               :severity :fatal
               :message (str "The baked lightmap atlas is missing or stale. Right-click "
                             (resource/proj-path resource)
                             " and choose 'Bake Lightmaps', then build again.")})
            (let [texture-targets (mapv #(prebaked-target _node-id %1 %2 nil)
                                        texture-build-resources texture-contents)
                  metadata-target (prebaked-target _node-id metadata-resource
                                                   metadata-content texture-targets)]
              [metadata-target])))))
    (catch Throwable error
      (g/map->error
        {:_node-id _node-id
         :_label :build-targets
         :severity :fatal
         :message (str "Unable to prepare baked lightmap: " (ex-message error))}))))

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
  (output save-value g/Any :cached produce-save-value)
  ;; Like probe volumes, lightmaps are baked explicitly. Normal Editor builds
  ;; repackage the last successful metadata and atlas outputs without baking.
  (output build-targets g/Any produce-lightmap-build-targets))

(g/defnk produce-probe-build-targets [_node-id resource pb _bake-report-sha256]
  (try
    (let [{:keys [brick-count]} (probe-grid-info pb)
          volume-resource (workspace/make-build-resource resource)
          brick-resources (mapv #(workspace/make-build-resource
                                   (derived-brick-resource resource %))
                                (range brick-count))
          volume-content (read-build-bytes volume-resource)
          volume (when volume-content
                   (protobuf/bytes->map-with-defaults @probe-volume-cls volume-content))
          sun-size (get pb :sun-shadow-resolution 0)
          sun-resource (when (pos? sun-size)
                         (when-let [path (:sun-shadow-texture volume)]
                           (some-> (derived-compiled-resource resource path "texturec")
                                   workspace/make-build-resource)))
          resources (cond-> brick-resources sun-resource (conj sun-resource))
          contents (mapv read-build-bytes resources)]
      (if (and volume-content
               (= sun-size (get volume :sun-shadow-resolution 0))
               (or (zero? sun-size) sun-resource)
               (every? some? contents))
        (let [targets (mapv #(prebaked-target _node-id %1 %2 nil) resources contents)
              volume-target (prebaked-target _node-id volume-resource volume-content targets)]
          [volume-target])
        (g/map->error
          {:_node-id _node-id
           :_label :build-targets
           :severity :fatal
           :message (str "Probe volume has not been baked for the current grid and sun settings. "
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

(def ^:private probe-preview-exposure 0.35)
(def ^:private probe-sh-y00 0.28209479177387814)
(def ^:private probe-sh-y1 0.48860251190291992)
(defn- probe-sh-width [pb]
  (let [order (get-in pb [:settings :sh-order] 1)]
    (* (inc order) (inc order))))

;; The scene preview uses a single position/color vertex buffer for all probes.
;; This gives every sphere a directional SH response without one draw call per
;; probe. Eight latitude and twelve longitude bands are sufficient for a gizmo
;; while keeping even medium-sized probe grids responsive.
(legacy-vtx/defvertex probe-sphere-vtx
  (vec3 position)
  (vec4 color))

(def ^:private probe-sphere-unit-vertices
  (vec (mapcat identity (geom/unit-sphere-pos-nrm 8 12))))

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
                          sh-width (* (inc (:sh-order brick)) (inc (:sh-order brick)))
                          coefficients (partition (* 3 sh-width) (:sh-coefficients brick))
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

(defn- normalized-vector [values fallback]
  (if (finite-vector? values 3)
    (let [length (Math/sqrt (reduce + (map #(* (double %) (double %)) values)))]
      (if (> length 1.0e-12)
        (mapv #(/ (double %) length) values)
        fallback))
    fallback))

(defn- probe-preview-basis [pb]
  (let [editor (:editor pb)
        direction (:preview-direction editor)
        normal (case direction
                 :probe-preview-direction-positive-x [1.0 0.0 0.0]
                 :probe-preview-direction-positive-y [0.0 1.0 0.0]
                 :probe-preview-direction-positive-z [0.0 0.0 1.0]
                 :probe-preview-direction-negative-x [-1.0 0.0 0.0]
                 :probe-preview-direction-negative-y [0.0 -1.0 0.0]
                 :probe-preview-direction-negative-z [0.0 0.0 -1.0]
                 :probe-preview-direction-custom
                 (normalized-vector (:preview-normal editor) [0.0 1.0 0.0])
                 nil)]
    (let [l1 (if normal
               [probe-sh-y00
                (* probe-sh-y1 (normal 0))
                (* probe-sh-y1 (normal 1))
                (* probe-sh-y1 (normal 2))]
               [probe-sh-y00 0.0 0.0 0.0])]
      (if (= 2 (get-in pb [:settings :sh-order] 1))
        (if normal
          (let [[x y z] normal]
            (into l1 [(* 1.0925484305920792 x y)
                      (* 1.0925484305920792 y z)
                      (* 0.31539156525252005 (- (* 3.0 z z) 1.0))
                      (* 1.0925484305920792 x z)
                      (* 0.5462742152960396 (- (* x x) (* y y)))]))
          (into l1 (repeat 5 0.0)))
        l1))))

(defn- evaluate-probe-sh [coefficients basis]
  (let [width (count basis)]
    (mapv (fn [offset]
          (max 0.0
               (reduce + (map * basis (subvec coefficients offset (+ offset width))))))
          [0 width (* 2 width)])))

(defn- aces-preview-channel [value]
  (let [x (max 0.0 (* probe-preview-exposure (double value)))
        numerator (* x (+ (* 2.51 x) 0.03))
        denominator (+ (* x (+ (* 2.43 x) 0.59)) 0.14)]
    (min 1.0 (max 0.0 (/ numerator denominator)))))

(defn- probe-preview-color [pb coefficients]
  (let [intensity (double (get-in pb [:runtime :intensity] 1.0))]
    (conj (mapv #(aces-preview-channel (* intensity %))
                (evaluate-probe-sh coefficients (probe-preview-basis pb)))
          1.0)))

(defn- probe-preview-color-for-normal [pb coefficients [nx ny nz]]
  (let [intensity (double (get-in pb [:runtime :intensity] 1.0))
        basis (let [l1 [probe-sh-y00
                        (* probe-sh-y1 (double nx))
                        (* probe-sh-y1 (double ny))
                        (* probe-sh-y1 (double nz))]]
                (if (= 2 (get-in pb [:settings :sh-order] 1))
                  (into l1 [(* 1.0925484305920792 nx ny)
                            (* 1.0925484305920792 ny nz)
                            (* 0.31539156525252005 (- (* 3.0 nz nz) 1.0))
                            (* 1.0925484305920792 nx nz)
                            (* 0.5462742152960396 (- (* nx nx) (* ny ny)))])
                  l1))]
    (conj (mapv #(aces-preview-channel (* intensity %))
                (evaluate-probe-sh coefficients basis))
          0.94)))

(defn- usable-probe? [probe]
  (contains? #{:valid :relocated :repaired} (:state probe)))

(defn- point-scene [node-id color positions point-size tags]
  (when (seq positions)
    {:node-id node-id
     :aabb geom/null-aabb
     :renderable {:render-fn scene-shapes/render-points
                  :tags tags
                  :passes [pass/outline]
                  :user-data {:color color
                              :point-size (double point-size)
                              :geometry {:primitive-type GL3/GL_POINTS
                                         :vbuf (position-vbuf positions)}}}}))

(defn- append-probe-sphere!
  [buffer pb {:keys [position coefficients radius color alpha]}]
  (let [[px py pz] position
        alpha (double (or alpha 0.94))]
    (reduce
      (fn [buffer [sx sy sz nx ny nz]]
        (let [[r g b _] (or color
                            (probe-preview-color-for-normal
                              pb coefficients [nx ny nz]))]
          (conj! buffer [(+ (double px) (* radius sx))
                         (+ (double py) (* radius sy))
                         (+ (double pz) (* radius sz))
                         r g b alpha])))
      buffer
      probe-sphere-unit-vertices)))

(defn- probe-sphere-vbuf [pb samples]
  (let [vertex-count (* (count samples) (count probe-sphere-unit-vertices))]
    (persistent!
      (reduce #(append-probe-sphere! %1 pb %2)
              (->probe-sphere-vtx vertex-count)
              samples))))

(defn- render-probe-spheres [^GL3 gl render-args renderables _renderable-count]
  (doseq [renderable renderables
          :let [sphere-vbuf (get-in renderable [:user-data :vbuf])]
          :when sphere-vbuf]
    (let [request-id (System/identityHashCode sphere-vbuf)
          vertex-binding (legacy-vtx/use-with request-id sphere-vbuf shaders/basic-color-local-space)]
      (gl/with-gl-bindings gl render-args [shaders/basic-color-local-space vertex-binding]
        (gl/gl-enable gl GL3/GL_CULL_FACE)
        (gl/gl-cull-face gl GL3/GL_BACK)
        (gl/gl-draw-arrays gl GL3/GL_TRIANGLES 0 (count sphere-vbuf))
        (gl/gl-disable gl GL3/GL_CULL_FACE)))))

(defn- probe-glyph-base-radius [{:keys [bounds-min bounds-max spacing]}]
  (let [positive-spacing (filter pos? (map double spacing))
        positive-extents (filter pos? (map #(- (double %2) (double %1))
                                           bounds-min bounds-max))
        reference-size (cond
                         (seq positive-spacing) (apply min positive-spacing)
                         (seq positive-extents) (* 0.25 (apply min positive-extents))
                         :else 1.0)]
    (* 0.16 reference-size)))

(defn- probe-sphere-scene [node-id pb samples]
  (when (seq samples)
    {:node-id node-id
     :aabb geom/null-aabb
     :renderable {:render-fn render-probe-spheres
                  :tags #{:probe-volume :probe-irradiance :gizmo}
                  :passes [pass/transparent]
                  :user-data {:vbuf (probe-sphere-vbuf pb samples)}}}))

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

(defn- inside-probe-bounds? [position bounds-min bounds-max]
  (every? true? (map <= bounds-min position bounds-max)))

(defn- fallback-probe-coefficients [pb]
  (let [fallback (get-in pb [:runtime :fallback-irradiance])
        [r g b] (if (= 3 (count fallback)) fallback [0.0 0.0 0.0])
        width (probe-sh-width pb)]
    (vec (mapcat (fn [value]
                   (cons (/ (double value) probe-sh-y00)
                         (repeat (dec width) 0.0)))
                 [r g b]))))

(defn- probe-axis-indices [value minimum spacing count]
  (if (or (<= count 1) (not (pos? spacing)))
    [0]
    (let [coordinate (min (double (dec count))
                          (max 0.0 (/ (- (double value) minimum) spacing)))
          lower (min (- count 2) (long (Math/floor coordinate)))]
      [lower (inc lower)])))

(defn- receiver-probe-coefficients [pb grid-info probes receiver]
  (let [{:keys [bounds-min bounds-max grid spacing]} grid-info
        inside? (inside-probe-bounds? receiver bounds-min bounds-max)
        fallback? (and (not inside?)
                       (= :probe-outside-volume-mode-fallback
                          (get-in pb [:runtime :outside-volume-mode])))]
    (if fallback?
      (fallback-probe-coefficients pb)
      (let [position (mapv #(min %3 (max %1 %2)) bounds-min receiver bounds-max)
            [x-indices y-indices z-indices]
            (mapv probe-axis-indices position bounds-min spacing grid)
            by-index (into {} (map (juxt :index identity)) probes)
            corners (for [z z-indices y y-indices x x-indices] [x y z])
            {:keys [weighted total-weight]}
            (reduce
              (fn [{:keys [weighted total-weight] :as result} [x y z]]
                (let [index (+ x (* (grid 0) (+ y (* (grid 1) z))))
                      probe (get by-index index)]
                  (if-not (and probe (usable-probe? probe))
                    result
                    (let [weight (reduce *
                                         (map (fn [value relocated axis-spacing axis-count]
                                                (if (or (<= axis-count 1)
                                                        (not (pos? axis-spacing)))
                                                  1.0
                                                  (max 0.0
                                                       (- 1.0 (/ (Math/abs (- (double value)
                                                                               (double relocated)))
                                                                 axis-spacing)))))
                                              position (:position probe) spacing grid))]
                      (if (not (pos? weight))
                        result
                        {:weighted (mapv + weighted
                                         (mapv #(* weight (double %))
                                               (:coefficients probe)))
                         :total-weight (+ total-weight weight)})))))
              {:weighted (vec (repeat (* 3 (probe-sh-width pb)) 0.0))
               :total-weight 0.0}
              corners)]
        (if (> total-weight 1.0e-8)
          (mapv #(/ (double %) total-weight) weighted)
          (fallback-probe-coefficients pb))))))

(defn- diagnostic-point-scene [node-id state probes point-size]
  (when (seq probes)
    (point-scene node-id (probe-state-colors state) (map :position probes)
                 point-size #{:probe-volume :probe-diagnostic :gizmo :outline})))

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
                                :geometry {:primitive-type GL3/GL_LINES
                                           :vbuf (line-vbuf points)}}}})))

(defn- receiver-position [pb grid-info]
  (let [authored (get-in pb [:editor :receiver-preview-position])]
    (if (finite-vector? authored 3)
      (mapv double authored)
      (mapv #(/ (+ %1 %2) 2.0)
            (:bounds-min grid-info) (:bounds-max grid-info)))))

(g/defnk produce-probe-scene [_node-id pb resource _bake-report-sha256]
  (let [{:keys [bounds-min bounds-max] :as grid-info} (probe-grid-info pb)
        aabb (types/->AABB (Point3d. (bounds-min 0) (bounds-min 1) (bounds-min 2))
                           (Point3d. (bounds-max 0) (bounds-max 1) (bounds-max 2)))
        probes (baked-probes resource pb)
        editor-settings (:editor pb)
        point-size (:probe-point-size editor-settings 5.0)
        diagnostic-point-size (max 2.5 (* 0.45 point-size))
        receiver (receiver-position pb grid-info)
        receiver-point-size (double (:receiver-point-size editor-settings 11.0))
        base-radius (probe-glyph-base-radius grid-info)
        probe-radius (* base-radius (/ (double point-size) 5.0))
        receiver-radius (* base-radius (/ receiver-point-size 11.0))
        probe-samples (when (pos? probe-radius)
                        (mapv (fn [probe]
                                {:position (:position probe)
                                 :coefficients (:coefficients probe)
                                 :radius probe-radius})
                              (filter usable-probe? probes)))
        receiver-samples (when (and (seq probes) (pos? receiver-radius))
                           (let [coefficients (receiver-probe-coefficients
                                                pb grid-info probes receiver)]
                             [{:position receiver
                               :radius (* 1.25 receiver-radius)
                               :color [1.0 1.0 1.0 1.0]
                               :alpha 1.0}
                              {:position receiver
                               :coefficients coefficients
                               :radius receiver-radius
                               :alpha 1.0}]))
        lines (when (:show-grid editor-settings) (grid-lines grid-info))
        irradiance-scene (probe-sphere-scene
                           _node-id pb (concat probe-samples receiver-samples))
        diagnostic-scenes (when (:show-probe-diagnostics editor-settings)
                            (concat
                              (keep #(diagnostic-point-scene
                                       _node-id % (filterv (fn [probe] (= % (:state probe))) probes)
                                       diagnostic-point-size)
                                    [:valid :relocated :repaired :invalid])
                              ;; Render high variance as a smaller yellow center so
                              ;; the underlying validity/relocation color remains visible.
                              (keep identity
                                    [(diagnostic-point-scene
                                       _node-id :high-variance
                                       (filterv :high-variance? probes)
                                       (max 2.0 (* 0.55 diagnostic-point-size)))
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
                                               :geometry {:primitive-type GL3/GL_LINES
                                                           :vbuf (line-vbuf lines)}}}}])
                   (when irradiance-scene [irradiance-scene])
                   diagnostic-scenes))}))

(g/defnode ProbeVolumeNode
  (inherits resource-node/ResourceNode)

  ;; Bob writes outside the watched source tree. The published report signals
  ;; that the bricks are ready, including to cached parent collection targets.
  (input _bake-report-sha256 g/Str :substitute nil)
  (property bake-report resource/Resource
            (dynamic visible (g/constantly false))
            (set (fn set-bake-report [evaluation-context self old-value new-value]
                   (project/resource-setter
                     evaluation-context self old-value new-value
                     [:sha256 :_bake-report-sha256]))))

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

(defn- load-probe-volume [_load-opts {self :node-id owner-resource :resource pb-map-without-defaults :source-value}]
  (let [report-path
        (string/replace (resource/proj-path owner-resource) #"\.probevolume$" "_probe_report.json")

        report-resource (workspace/resolve-resource owner-resource report-path)

        pb
        (protobuf/inject-defaults @probe-volume-desc-cls pb-map-without-defaults)

        editor-defaults
        {:show-bounds true
         :show-grid true
         :show-probe-diagnostics true
         :preview-direction :probe-preview-direction-ambient
         :preview-normal [0.0 1.0 0.0]
         :probe-point-size 5.0
         :receiver-point-size 11.0}]
    (concat
      (g/set-property self :bake-report report-resource)
      (g/set-property self :pb (update pb :editor #(merge editor-defaults %))))))

(defn- register-resource-types [workspace]
  (concat
    (resource-node/register-ddf-resource-type
      workspace
      :ext "lightmap"
      :build-ext "lightmapc"
      :label "Lightmap"
      :node-type LightmapNode
      :ddf-type @lightmap-desc-cls
      :sanitize-fn (partial read-descriptor @lightmap-desc-cls)
      :pb-encode-fn (partial convert-descriptor @lightmap-desc-cls "write")
      :template "/lightbaker/editor/resources/templates/template.lightmap"
      :load-fn load-lightmap
      :icon "icons/32/Icons_21-Light.png"
      :category (localization/message "resource.category.lights")
      :view-types [:cljfx-form-view :text]
      :view-opts {}
      :tags #{:component}
      :tag-opts {:component {:transform-properties #{}}})
    (resource-node/register-ddf-resource-type
      workspace
      :ext "probevolume"
      :build-ext "probevolumec"
      :label "Probe Volume"
      :node-type ProbeVolumeNode
      :ddf-type @probe-volume-desc-cls
      :sanitize-fn (partial read-descriptor @probe-volume-desc-cls)
      :pb-encode-fn (partial convert-descriptor @probe-volume-desc-cls "write")
      :template "/lightbaker/editor/resources/templates/template.probevolume"
      :load-fn load-probe-volume
      :icon "icons/32/Icons_21-Light.png"
      :category (localization/message "resource.category.lights")
      :view-types [:cljfx-form-view :text]
      :view-opts {}
      :tags #{:component}
      :tag-opts {:component {:transform-properties #{}}})))

(fn [workspace]
  (g/transact (register-resource-types workspace)))
