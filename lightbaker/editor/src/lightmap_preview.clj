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

(ns lightmap-preview
  (:require [clojure.string :as string]
            [dynamo.graph :as g]
            [editor.defold-project :as project]
            [editor.gl.texture :as texture]
            [editor.model :as model]
            [editor.model-scene :as model-scene]
            [editor.resource :as resource]
            [util.coll :as coll]))

(set! *warn-on-reflection* true)

;; The 1x1 PNG stores unit irradiance in the preview shader's encoding:
;; round(255 * 0.35 / (1 + 0.35)) = 66 in each channel.
(def ^:private neutral-path "/lightbaker/assets/lightmap_neutral.png")

(defn- preview-material? [material]
  (coll/any?
    (fn [{:keys [sampler texture]}]
      (and (= "lightmap" sampler)
           (= neutral-path (if (string? texture) texture (resource/resource->proj-path texture)))))
    (:textures material)))

(defn- preview-path [resolve-resource-fn owner-resource]
  (let [model-path (resource/proj-path owner-resource)
        matching-path (string/replace model-path #"\.[^.]+$" ".lightmap")
        matching-lightmap (resolve-resource-fn owner-resource matching-path)

        lightmap-path
        (if (resource/exists? matching-lightmap)
          matching-path
          (let [parent-path (resource/parent-proj-path model-path)

                directory
                (resolve-resource-fn owner-resource (or (coll/not-empty parent-path) "/"))

                lightmaps
                (filterv #(= "lightmap" (resource/type-ext %)) (resource/children directory))]
            (when (= 1 (count lightmaps))
              (resource/proj-path (first lightmaps)))))]
    (when lightmap-path
      (string/replace lightmap-path #"\.lightmap$" "_lightmap_preview.png"))))

(defn- apply-preview [preview material-names {:keys [name gpu-textures] :as info}]
  (let [binding (get gpu-textures "lightmap")]
    (if-not (and binding (contains? material-names name))
      info
      (assoc-in info
                [:gpu-textures "lightmap"]
                (-> preview
                    (texture/set-params (:params binding))
                    (texture/set-base-unit (first (:texture-units binding))))))))

;; Only change the scene output. The original ModelNode still owns the model's
;; properties, save data and build targets, all of which use the neutral PNG.
(g/defnode LightmappedModelNode
  (inherits model/ModelNode)

  (input preview-texture g/Any :substitute nil)
  (property preview-resource resource/Resource
            (dynamic visible (g/constantly false))
            (set (fn set-preview-resource [evaluation-context self old-value new-value]
                   (project/resource-setter evaluation-context self old-value new-value
                                            [:gpu-texture :preview-texture]))))

  (output material-name->material-scene-info g/Any :cached
          (g/fnk [material-scene-infos preview-texture ^:try materials]
            (model-scene/make-material-name->material-scene-info
              (if-not (and preview-texture (not (g/error? materials)))
                material-scene-infos
                (let [material-names
                      (coll/into-> materials #{}
                        (filter preview-material?)
                        (map :name))]
                  (mapv (partial apply-preview preview-texture material-names) material-scene-infos)))))))

(defn- load-model [load-fn {:keys [resolve-resource-fn] :as options}
                   {:keys [node-id owner-resource source-value] :as info}]
  (let [transactions (load-fn options info)]
    (if-not (coll/any? preview-material? (:materials source-value))
      transactions
      (if-let [path (preview-path resolve-resource-fn owner-resource)]
        ;; Connect even if missing so the editor notices the first bake.
        [transactions (g/set-property node-id :preview-resource (resolve-resource-fn owner-resource path))]
        transactions))))

(defn- install-preview [types]
  (let [{:keys [node-type load-fn]} (get types "model")]
    (if-not (= model/ModelNode node-type)
      types
      (update types "model" assoc
              :node-type LightmappedModelNode
              :load-fn (partial load-model load-fn)))))

(fn [workspace]
  (g/transact
    (g/non-undoable
      (g/update-property workspace :resource-types install-preview))))
