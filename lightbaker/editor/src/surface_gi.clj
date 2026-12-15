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

(ns surface-gi
  (:require [clojure.string :as string]
            [dynamo.graph :as g]
            [editor.app-view :as app-view]
            [editor.console :as console]
            [editor.defold-project :as project]
            [editor.disk :as disk]
            [editor.disk-availability :as disk-availability]
            [editor.handler :as handler]
            [editor.localization :as localization]
            [editor.progress :as progress]
            [editor.protobuf :as protobuf]
            [editor.resource :as resource]
            [editor.resource-node :as resource-node]
            [editor.ui :as ui]
            [editor.workspace :as workspace]
            [util.coll :as coll])
  (:import [java.lang.reflect InvocationTargetException Method]))

(set! *warn-on-reflection* true)

(def ^:private descriptor-class
  (delay (workspace/load-class! "com.defold.lightbaker.proto.LightbakerDDF$SurfaceGIDesc")))

(defn- set-field [{:keys [node-id]} path value]
  (let [stored-value
        (if (= [:collection] path)
          (resource/resource->proj-path value)
          value)]
    (g/update-property node-id :descriptor assoc-in path stored-value)))

(defn- sections [{:keys [base-name group-a-name group-b-name]}]
  [{:title "Surface GI"
    :fields [{:path [:collection]
              :type :resource
              :filter "collection"
              :label "Collection"
              :help "Use a bake collection containing the static models and fixed light rig."}
             {:path [:spacing]
              :type :number
              :minimum 0.0
              :label "Patch Spacing"
              :help "World units. Zero selects automatic spacing."}
             {:path [:transfer-rays]
              :type :choicebox
              :label "Transfer Rays"
              :options [[128 "128"] [256 "256"] [512 "512"] [1024 "1024"]]
              :help "All settings keep 128 links per patch."}
             {:path [:fixed-rays]
              :type :integer
              :minimum 0
              :maximum 4096
              :label "Fixed Lighting Rays"
              :help "Multiples of eight. Zero reuses the transfer links for fixed lighting."}
             {:path [:contact-range] :type :number :minimum 0.001 :maximum 10000.0 :label "Contact Range"}
             {:path [:exposed-receivers]
              :type :boolean
              :label "Prefer Exposed Receivers"
              :help "Requires at least 64 fixed lighting rays."}
             {:path [:distant-bounce]
              :type :boolean
              :label "Separate Distant Bounce"
              :help "Requires at least 64 fixed lighting rays."}]}
   {:title "Sky"
    :fields [{:path [:sky-red] :type :number :minimum 0.0 :label "Linear Red"}
             {:path [:sky-green] :type :number :minimum 0.0 :label "Linear Green"}
             {:path [:sky-blue] :type :number :minimum 0.0 :label "Linear Blue"}
             {:path [:sky-intensity]
              :type :number
              :minimum 0.0
              :label "Intensity"
              :help "The sky contributes to the base group."}]}
   {:title "Lighting Groups"
    :fields [{:path [:base-name] :type :string :label "Base"}
             {:path [:group-a-name] :type :string :label "Group A"}
             {:path [:group-b-name] :type :string :label "Group B"}
             {:path [:smooth-falloff] :type :boolean :label "Smooth Range Falloff"}
             {:path [:lights]
              :type :table
              :label "Light Rules"
              :full-width true
              :help "Use /object#component or /rig/*#light. Unmatched lights stay live. Keep static lights out of the running collection. Mixed requires a direct-only runtime light."
              :columns [{:path [:component] :type :string :label "Component" :default "/lamp#light"}
                        {:path [:mode]
                         :type :choicebox
                         :label "Bake Mode"
                         :default :surface-light-static
                         :options [[:surface-light-static "Static"]
                                   [:surface-light-mixed "Mixed"]
                                   [:surface-light-dynamic "Dynamic"]
                                   [:surface-light-disabled "Disabled"]]}
                        {:path [:group]
                         :type :choicebox
                         :label "Group"
                         :default 0
                         :options [[0 base-name] [1 group-a-name] [2 group-b-name]]}
                        {:path [:near-clip] :type :number :label "Near Clip" :default 0.01}]}]}
   {:title "Contributors"
    :fields [{:path [:include-component-paths]
              :type :list
              :label "Include Models"
              :help "Leave empty to include all models."
              :element {:type :string :default "/static/**"}}
             {:path [:exclude-component-paths]
              :type :list
              :label "Exclude Models"
              :element {:type :string :default "/dynamic/**"}}
             {:path [:shadow-exclude]
              :type :list
              :label "Ignore Fixture Shells"
              :help "Material slots skipped by fixed lighting rays."
              :element {:type :string :default "LampGlass"}}]}
   {:title "Local Detail"
    :fields [{:path [:detail-spacing]
              :type :number
              :label "Fine Spacing"
              :minimum 0.0
              :help "Zero disables the box. Otherwise use a finer spacing than the main grid."}
             {:path [:min-x] :type :number :label "Minimum X"}
             {:path [:min-y] :type :number :label "Minimum Y"}
             {:path [:min-z] :type :number :label "Minimum Z"}
             {:path [:max-x] :type :number :label "Maximum X"}
             {:path [:max-y] :type :number :label "Maximum Y"}
             {:path [:max-z] :type :number :label "Maximum Z"}]}])

(g/defnk produce-form-data [_node-id descriptor resource]
  (let [form-sections (sections descriptor)

        values
        (coll/into-> form-sections {}
          (mapcat :fields)
          (map (fn [{:keys [path]}]
                 [path (get-in descriptor path)])))

        collection
        (workspace/resolve-resource resource (:collection descriptor))]
    {:navigation false
     :form-ops {:user-data {:node-id _node-id}
                :set set-field}
     :sections form-sections
     :values (assoc values [:collection] collection)}))

(g/defnode SurfaceGINode
  (inherits resource-node/ResourceNode)
  (property descriptor g/Any
            (dynamic visible (g/constantly false)))
  (output form-data g/Any :cached produce-form-data)
  (output save-value g/Any :cached
          (g/fnk [descriptor]
            (protobuf/clear-defaults @descriptor-class descriptor)))
  ;; The runtime consumes only the published .giz via custom resources.
  (output build-targets g/Any (g/constantly [])))

(defn- load-surface-gi [_load-opts {self :node-id descriptor :source-value}]
  (g/set-property self :descriptor
    (protobuf/inject-defaults @descriptor-class descriptor)))

(def ^:private operation-method
  (delay
    (let [^Class launcher
          (workspace/load-class! "com.defold.extension.pipeline.SurfaceGIBake")]
      (.getMethod launcher
                  "run"
                  (into-array Class [String String String])))))

(defn- invoke-operation! [directory path operation]
  (let [^Method method @operation-method]
    (try
      (.invoke method nil (object-array [directory path operation]))
      (catch InvocationTargetException error
        (throw (.getCause error))))))

(defonce ^:private baking (atom false))

(defn- run-operation! [workspace changes-view path {:keys [operation progress-label]}]
  (let [directory (.getAbsolutePath (workspace/project-directory workspace))

        message
        (localization/message "lightbaker.progress.surface-gi"
                              {}
                              (str progress-label " " path))]
    (app-view/render-main-task-progress! (progress/make-indeterminate message))
    (future
      (try
        (let [report (invoke-operation! directory path operation)]
          (run! console/append-console-line! (string/split-lines report))
          (ui/run-later
            (disk/async-reload! (app-view/make-render-task-progress :resource-sync)
                                workspace [] changes-view)))
        (catch Throwable error
          (console/append-console-entry! :extension-error (str "Surface GI " path " — " error)))
        (finally
          (app-view/render-main-task-progress! progress/done)
          (reset! baking false))))))

(handler/defhandler ::bake :global
  (active? [selection selection-context]
    (let [item (first selection)]
      (and (= :asset-browser selection-context)
           (= 1 (count selection))
           (resource/editable-resource? item)
           (not (resource/read-only? item))
           (= "surfacegi" (resource/ext item)))))
  (enabled? []
    (and (not @baking) (disk-availability/available?)))
  (run [selection app-view changes-view project prefs workspace user-data]
    (let [path (resource/proj-path (first selection))]
      (when (compare-and-set! baking false true)
        (app-view/async-save!
          app-view changes-view project prefs project/dirty-save-data
          (fn after-save! [successful _render-reload-progress! _render-save-progress!]
            (if successful
              (run-operation! workspace changes-view path user-data)
              (reset! baking false))))))))

(handler/register-menu! ::bake-menu :editor.asset-browser/context-menu-end
  [{:label "Bake Surface GI"
    :command ::bake
    :user-data {:operation "--bake" :progress-label "Baking Surface GI"}}
   {:label "Bake and Enable Surface GI in DRP"
    :command ::bake
    :user-data {:operation "--enable" :progress-label "Connecting Surface GI"}}
   {:label "Check Surface GI Bake"
    :command ::bake
    :user-data {:operation "--check" :progress-label "Checking Surface GI"}}
   {:label "Restore Previous Project Settings"
    :command ::bake
    :user-data {:operation "--restore" :progress-label "Restoring settings for"}}])

(fn register-surface-gi! [workspace]
  (g/transact
    (resource-node/register-ddf-resource-type
      workspace
      :ext "surfacegi"
      :build-ext "surfacegirequest"
      :label "Surface GI"
      :node-type SurfaceGINode
      :ddf-type @descriptor-class
      :load-fn load-surface-gi
      :template "/lightbaker/editor/resources/templates/template.surfacegi"
      :icon "icons/32/Icons_21-Light.png"
      :category (localization/message "resource.category.lights")
      :view-types [:cljfx-form-view :text]
      :view-opts {})))
