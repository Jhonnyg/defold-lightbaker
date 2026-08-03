;; Copyright 2026 The Defold Foundation
;; Licensed under the Defold License version 1.0.

(ns editor.lightbaker
  (:require [dynamo.graph :as g]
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

(def ^:private atlas-sizing-options
  [[:atlas-sizing-mode-fixed "Fixed dimensions"]
   [:atlas-sizing-mode-texel-density "Texel density"]])

(def ^:private uv-generation-options
  [[:uv-generation-mode-require-existing "Require existing UV1"]
   [:uv-generation-mode-generate-missing "Generate missing UV1"]
   [:uv-generation-mode-regenerate-all "Regenerate all UV1"]])

(defn- set-form-op [{:keys [node-id]} path value]
  (g/update-property node-id :pb assoc-in path
                     (if (= [:collection] path)
                       (resource/resource->proj-path value)
                       value)))

(defn- clear-form-op [{:keys [node-id]} path]
  (g/update-property node-id :pb util/dissoc-in path))

(g/defnk produce-form-data [_node-id pb resource]
  {:navigation false
   :form-ops {:user-data {:node-id _node-id}
              :set set-form-op
              :clear clear-form-op}
   :sections
   [{:title "Lightmap"
     :fields [{:path [:format-version]
               :label "Format Version"
               :type :integer}
              {:path [:collection]
               :label "Collection"
               :type :resource
               :filter "collection"}
              {:path [:uv-generation]
               :label "UV Generation"
               :type :choicebox
               :options uv-generation-options}]}
    {:title "Atlas"
     :fields [{:path [:atlas :sizing-mode]
               :label "Sizing"
               :type :choicebox
               :options atlas-sizing-options}
              {:path [:atlas :width]
               :label "Width"
               :type :integer}
              {:path [:atlas :height]
               :label "Height"
               :type :integer}
              {:path [:atlas :texels-per-world-unit]
               :label "Texels Per World Unit"
               :type :number}
              {:path [:atlas :max-width]
               :label "Maximum Width"
               :type :integer}
              {:path [:atlas :max-height]
               :label "Maximum Height"
               :type :integer}
              {:path [:atlas :padding-texels]
               :label "Padding"
               :type :integer}]}
    {:title "Bake"
     :fields [{:path [:bake :samples-per-texel]
               :label "Samples Per Texel"
               :type :integer}
              {:path [:bake :max-bounces]
               :label "Maximum Bounces"
               :type :integer}
              {:path [:bake :random-seed]
               :label "Random Seed"
               :type :integer}
              {:path [:bake :denoise-iterations]
               :label "Denoise Iterations"
               :type :integer}
              {:path [:bake :firefly-clamp]
               :label "Firefly Clamp"
               :type :number}]}
    {:title "Environment"
     :fields [{:path [:environment :color]
               :label "Color"
               :type :vec4}
              {:path [:environment :intensity]
               :label "Intensity"
               :type :number}]}]
   :values (assoc (into {}
                 (map (fn [path] [path (get-in pb path)]))
                 [[:format-version]
                  [:collection]
                  [:uv-generation]
                  [:atlas :sizing-mode]
                  [:atlas :width]
                  [:atlas :height]
                  [:atlas :texels-per-world-unit]
                  [:atlas :max-width]
                  [:atlas :max-height]
                  [:atlas :padding-texels]
                  [:bake :samples-per-texel]
                  [:bake :max-bounces]
                  [:bake :random-seed]
                  [:bake :denoise-iterations]
                  [:bake :firefly-clamp]
                  [:environment :color]
                  [:environment :intensity]])
                  [:collection]
                  (workspace/resolve-resource resource (:collection pb)))})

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
