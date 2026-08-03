;; Copyright 2026 The Defold Foundation
;; Licensed under the Defold License version 1.0.

(ns editor.lightbaker
  (:require [clojure.string :as string]
            [dynamo.graph :as g]
            [editor.localization :as localization]
            [editor.protobuf :as protobuf]
            [editor.resource :as resource]
            [editor.resource-node :as resource-node]
            [editor.util :as util]
            [editor.workspace :as workspace]))

(set! *warn-on-reflection* true)

(def ^:private lightmap-desc-cls
  (delay (workspace/load-class!
           "com.defold.lightbaker.proto.LightmapDDF$LightmapDesc")))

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

(defn- register-resource-types [workspace]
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
    :view-opts {}))

(fn [workspace]
  (g/transact (register-resource-types workspace)))
