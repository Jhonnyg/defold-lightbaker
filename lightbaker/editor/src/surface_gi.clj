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
            [editor.collection :as collection]
            [editor.console :as console]
            [editor.defold-project :as project]
            [editor.dialogs :as dialogs]
            [editor.disk :as disk]
            [editor.disk-availability :as disk-availability]
            [editor.form :as form]
            [editor.game-object :as game-object]
            [editor.handler :as handler]
            [editor.localization :as localization]
            [editor.progress :as progress]
            [editor.protobuf :as protobuf]
            [editor.resource :as resource]
            [editor.resource-node :as resource-node]
            [editor.ui :as ui]
            [editor.workspace :as workspace]
            [util.coll :as coll])
  (:import [clojure.lang Reflector]
           [java.io File IOException]
           [java.lang.reflect InvocationTargetException Method]
           [java.nio.file FileAlreadyExistsException Files OpenOption StandardOpenOption]))

(set! *warn-on-reflection* true)

(def ^:private descriptor-class
  (delay (workspace/load-class! "com.defold.lightbaker.proto.LightbakerDDF$SurfaceGIDesc")))

(def ^:private authoring-class
  (delay (workspace/load-class! "com.defold.extension.pipeline.BakeAuthoring")))

;; The form and selection handlers always edit typed settings. Only the
;; resource reader and writer translate between them and the on-disk format.
(defn- convert-descriptor [^String operation descriptor]
  (let [message-class @descriptor-class
        message (protobuf/map->pb message-class descriptor)

        converted
        (Reflector/invokeStaticMethod
          ^Class @authoring-class
          operation
          (object-array [message]))]
    (protobuf/pb->map-without-defaults converted)))

(defn- read-descriptor [_read-options _resource source]
  (convert-descriptor "read" source))

(defn- write-descriptor [descriptor]
  (convert-descriptor "writeSurface" descriptor))

(defn- set-field [{:keys [node-id]} path value]
  (let [stored-value
        (if (= [:collection] path)
          (resource/resource->proj-path value)
          value)]
    (g/update-property node-id :descriptor assoc-in path stored-value)))

(def ^:private capture-position
  [{:path [:x] :type :number :label "Capture X" :default 0.0}
   {:path [:y] :type :number :label "Capture Y" :default 1.65}
   {:path [:z] :type :number :label "Capture Z" :default 0.0}])

(defn- probe-form [probe]
  (let [fields
        (into capture-position
              [{:path [:mask]
                :type :choicebox
                :label "Coverage"
                :default 3
                :options [[3 "Room and local"] [1 "Room only"] [2 "Local only"]]}
               {:path [:min-x] :type :number :label "Box Minimum X" :default -4.0}
               {:path [:min-y] :type :number :label "Box Minimum Y" :default 0.0}
               {:path [:min-z] :type :number :label "Box Minimum Z" :default -4.0}
               {:path [:max-x] :type :number :label "Box Maximum X" :default 4.0}
               {:path [:max-y] :type :number :label "Box Maximum Y" :default 4.0}
               {:path [:max-z] :type :number :label "Box Maximum Z" :default 4.0}
               {:path [:fade-x] :type :number :label "Fade Width X" :default 1.0}
               {:path [:fade-z] :type :number :label "Fade Width Z" :default 1.0}
               {:path [:custom-influence]
                :type :boolean
                :label "Custom Influence Area"
                :default false
                :help "By default the projection box extends by one fade width on each side for blending. Enable to set the outer limits yourself."}])]
    {:sections
     [{:fields
       ;; The form requests all defaults with a nil row when adding a probe.
       (cond-> fields
         (or (nil? probe) (:custom-influence probe))
         (into [{:path [:left] :type :number :label "Influence Minimum X" :default -5.0}
                {:path [:right] :type :number :label "Influence Maximum X" :default 5.0}
                {:path [:near-z] :type :number :label "Influence Minimum Z" :default -5.0}
                {:path [:far-z] :type :number :label "Influence Maximum Z" :default 5.0}]))}]}))

(defn- reflection-section [{:keys [bake-reflections]}]
  (let [toggle
        {:path [:bake-reflections]
         :type :boolean
         :label "Bake Reflections"
         :help "Requires DRP with relightable reflections. Save and run Bake and Enable Surface GI in DRP after changing this setting."}]
    {:title "Reflections"
     :fields
     (if-not bake-reflections
       [toggle]
       [toggle
        {:path [:hybrid-reflections]
         :type :boolean
         :label "Follow GI Quality"
         :help "Standard uses probes. High and Ultra add screen space reflections. Uncheck to start with probes only."}
        {:path [:reflection-resolution]
         :type :choicebox
         :label "Polished Face Size"
         :options [[32 "32 pixels"] [64 "64 pixels"]]
         :help "Higher resolutions preserve more detail on polished surfaces and use more memory."}
        {:path [:material-aware-reflections]
         :type :boolean
         :label "Use Material Roughness"
         :help "Skip sharp reflection levels where no nearby materials need them."}
        {:path [:fit-reflection-probes]
         :type :boolean
         :label "Refine Capture Positions"
         :help "Allow the baker to move captures inside their boxes to improve coverage."}
        {:path [:reflection-gap-budget]
         :type :integer
         :minimum 0
         :maximum 7
         :label "Extra Probes"
         :help "Maximum probes to add for gaps in coverage. The total is capped at eight."}
        {:path [:reflection-probes]
         :type :table-2panel
         :full-width true
         :label "Reflection Probes"
         :help "Leave empty for a single box around the scene. To place boxes visually, right-click in the collection and choose Surface GI → Reflection Probes. All positions are in world units."
         :panel-key {:path [:name] :type :string :label "Name" :default "Room" :pref-width 125}
         :summary-columns capture-position
         :panel-form-fn probe-form}])}))

(defn- sections [{:keys [base-name group-a-name group-b-name] :as descriptor}]
  [{:title "Surface GI"
    :fields [{:path [:collection]
              :type :resource
              :filter "collection"
              :label "Collection"
              :help "Open this collection and right-click a model or light in the Scene or Outline to configure Surface GI. Use Preview Surface GI Setup on this file to check the result."}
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
   (reflection-section descriptor)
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
              :help "Select lights in the collection or enter a pattern such as /rig/*#light. Unmatched lights stay live. DRP removes Static and Disabled lights from the playable copy. Mixed requires manual setup."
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
              :help "Leave empty to include all models. Exclude Models takes priority."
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
  ;; The runtime consumes the published GI files via custom resources.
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

;; Component URLs include nested collection instances and unsaved ID changes.
;; Selecting a game object targets its own components, never its child objects.
(defn- selected-components [selection active-resource evaluation-context]
  (when (= "collection" (some-> active-resource resource/ext))
    (let [basis (:basis evaluation-context)
          node-ids (handler/selection->node-ids selection evaluation-context)

          component-nodes
          (fn component-nodes [node-id]
            (if (g/node-instance? basis collection/GameObjectInstanceNode node-id)
              (let [outline
                    (g/node-value node-id :node-outline evaluation-context)]
                (mapv :node-id (:children outline)))
              [node-id]))

          component-entry
          (fn component-entry [node-id]
            (let [source
                  (g/node-value node-id :source-resource evaluation-context)

                  kind
                  (when (resource/resource? source) (resource/ext source))

                  path (g/node-value node-id :url evaluation-context)]
              (when (and (#{"model" "point_light" "spot_light" "directional_light" "ambient_light"} kind)
                         (string? path)
                         (string/starts-with? path "/")
                         (not (string/includes? path "*")))
                [path kind])))]
      (coll/into-> node-ids (sorted-map)
        (filter #(= active-resource (resource-node/owner-resource basis %)))
        (mapcat component-nodes)
        (filter #(g/node-instance? basis game-object/ComponentNode %))
        (keep component-entry)))))

(defn- matching-setups [project active-resource evaluation-context]
  (let [basis (:basis evaluation-context)
        collection-path (resource/proj-path active-resource)
        nodes (g/node-value project :nodes-by-resource-path evaluation-context)]
    (coll/into-> nodes (sorted-map)
      (filter (fn [[path node-id]]
                (and (string/ends-with? path ".surfacegi")
                     (g/node-instance? basis SurfaceGINode node-id)
                     (let [file (resource-node/resource basis node-id)]
                       (and (resource/editable-resource? file)
                            (not (resource/read-only? file))))
                     (= collection-path (:collection (g/node-value node-id :descriptor evaluation-context)))))))))

;; Use the baker's segment-aware * and ** matching for shared rules.
(def ^:private matches-method
  (delay
    (let [^Class discovery
          (workspace/load-class! "com.defold.extension.pipeline.SceneDiscovery")]
      (.getMethod discovery "matches" (into-array Class [String String])))))

(defn- matches-path? [pattern path]
  (or (= pattern path)
      (and (string? pattern)
           (string/includes? pattern "*")
           (.invoke ^Method @matches-method nil (object-array [pattern path])))))

(defn- matching-wildcard [patterns paths]
  (coll/first-where
    (fn [pattern]
      (and (string? pattern)
           (string/includes? pattern "*")
           (coll/any? #(matches-path? pattern %) paths)))
    patterns))

(defn- add-paths [patterns paths]
  (coll/into-> paths (vec patterns)
    (remove (fn [path] (coll/any? #(matches-path? % path) patterns)))))

(defn- include-models [descriptor paths only]
  (let [includes (:include-component-paths descriptor)
        excludes (:exclude-component-paths descriptor)]
    ;; An empty include list already means all models.
    (cond-> descriptor
      (coll/not-empty excludes)
      (assoc :exclude-component-paths (coll/into-> excludes [] (remove (set paths))))

      only
      (assoc :include-component-paths paths)

      (and (not only) (coll/not-empty includes))
      (assoc :include-component-paths (add-paths includes paths)))))

(defn- set-light-rules [rules paths mode group]
  (let [selected (set paths)
        existing (coll/into-> rules #{} (map :component))

        assign
        (fn assign [rule]
          (cond-> (assoc rule :mode mode)
            (some? group) (assoc :group group)))]
    (if-not mode
      (coll/into-> rules [] (remove #(selected (:component %))))
      (let [updated (mapv #(if (selected (:component %)) (assign %) %) rules)]
        (coll/into-> paths updated
          (remove existing)
          (map #(assign {:component % :group 0 :near-clip 0.01})))))))

(defn- apply-selection [descriptor {:keys [action paths mode group]}]
  (case action
    :include (include-models descriptor paths false)
    :only (include-models descriptor paths true)
    :exclude (update descriptor :exclude-component-paths add-paths paths)
    :light (update descriptor :lights set-light-rules paths mode group)))

(defn- edit-option [label node-id edit]
  ;; Context menus do not refresh check marks like the main menu does.
  {:label (if (:selected edit) (str label " (current)") label)
   :command ::edit-selection
   :user-data (assoc edit :node-id node-id :label label)})

(defn- model-options [node-id descriptor paths]
  (let [includes (:include-component-paths descriptor)
        excludes (:exclude-component-paths descriptor)
        shared-exclusion (matching-wildcard excludes paths)

        included
        (fn included [path]
          (and (or (coll/empty? includes)
                   (coll/any? #(matches-path? % path) includes))
               (coll/not-any? #(matches-path? % path) excludes)))]
    (if shared-exclusion
      [(edit-option (str "Edit Exclusion " shared-exclusion "…") node-id {:action :open})]
      [(edit-option "Include Models in Bake" node-id
                    {:action :include :paths paths :selected (coll/every? included paths)})
       (edit-option "Exclude Models from Bake" node-id
                    {:action :exclude :paths paths :selected (coll/not-any? included paths)})
       (edit-option "Bake Only Selected Models" node-id {:action :only :paths paths})])))

(defn- light-options [node-id descriptor components paths]
  (let [rules (:lights descriptor)
        shared-rule (matching-wildcard (mapv :component rules) paths)
        rules-by-path (coll/pair-map-by :component identity rules)

        option
        (fn option [label mode group]
          (let [selected
                (coll/every?
                  (fn [path]
                    (let [rule (rules-by-path path)]
                      (and (= mode (:mode rule :surface-light-dynamic))
                           (or (nil? group) (= group (:group rule))))))
                  paths)]
            (edit-option label node-id
                         {:action :light :paths paths :mode mode :group group :selected selected})))]
    (if shared-rule
      [(edit-option (str "Edit Shared Light Rule " shared-rule "…") node-id {:action :open})]
      (let [groups ((juxt :base-name :group-a-name :group-b-name) descriptor)

            static-options
            (if (coll/every? #(#{"point_light" "spot_light"} (components %)) paths)
              (coll/into-> groups []
                (map-indexed (fn [group label]
                               (option (str "Bake into " label) :surface-light-static group))))
              [])]
        (cond-> (conj static-options
                      (option "Keep Lights Live" :surface-light-dynamic nil)
                      (option "Disable Lights" :surface-light-disabled nil))
          (coll/any? rules-by-path paths)
          (conj (edit-option "Remove Light Rules" node-id {:action :light :paths paths})))))))

(defn- probe-options [node-id descriptor]
  (let [rows (:reflection-probes descriptor)

        defaults
        (form/two-panel-defaults (last (:fields (reflection-section descriptor))))

        option
        (fn option [label action index]
          {:label label
           :command :reflection-probes/edit
           :user-data {:node-id node-id :action action :index index :defaults defaults :baking baking}})

        choices
        (mapv (fn [index row]
                (option (str (inc (long index)) "  " (:name row)) :select index))
              (range (count rows)) rows)]
    {:label "Reflection Probes"
     :children
     (cond-> choices
       (< (count rows) 8) (conj (option "Add at Editor Camera" :add nil))
       (coll/not-empty rows) (conj (option "Frame Selected Probe" :frame nil)
                                   (option "Fit Box to Selection" :fit nil)
                                   (option "Delete Selected Probe" :delete nil))
       true (conj (option "Show Last Bake" :baked nil)
                  (option "Finish Editing Probes" :finish nil)))}))

(defn- setup-options [path node-id components evaluation-context]
  (let [descriptor (g/node-value node-id :descriptor evaluation-context)
        paths (coll/keys components)
        models (filterv #(= "model" (components %)) paths)
        lights (filterv #(not= "model" (components %)) paths)]
    (cond-> []
      (coll/not-empty models) (into (model-options node-id descriptor models))
      (coll/not-empty lights) (into (light-options node-id descriptor components lights))
      (:bake-reflections descriptor) (conj (probe-options node-id descriptor))
      true (conj (edit-option (str "Open " path) node-id {:action :open})))))

(handler/defhandler ::configure :workbench
  (active? [selection active-resource project evaluation-context]
    (and (= "collection" (some-> active-resource resource/ext))
         (or (coll/not-empty (selected-components selection active-resource evaluation-context))
             (coll/any? (fn [[_ node-id]]
                          (:bake-reflections (g/node-value node-id :descriptor evaluation-context)))
                        (matching-setups project active-resource evaluation-context)))))
  (options [selection active-resource project evaluation-context]
    (let [components
          (selected-components selection active-resource evaluation-context)

          setups (matching-setups project active-resource evaluation-context)]
      (case (count setups)
        0 [{:label "Create Surface GI for Collection…" :command ::create-setup}]
        1 (let [[path node-id] (first setups)]
            (setup-options path node-id components evaluation-context))
        (mapv (fn [[path node-id]]
                {:label path
                 :children (setup-options path node-id components evaluation-context)})
              setups)))))

(defn- create-setup! [workspace active-resource ^File file]
  (let [directory (workspace/project-directory workspace)
        target (.toPath (.getCanonicalFile file))

        source
        (write-descriptor {:format-version 1 :collection (resource/proj-path active-resource)})]
    (when-not (.startsWith target (.toPath (.getCanonicalFile directory)))
      (throw (IOException. "Choose a location inside this project.")))
    (Files/writeString target
                       ^String (protobuf/map->str @descriptor-class source)
                       (into-array OpenOption [StandardOpenOption/CREATE_NEW]))
    (workspace/resource-sync! workspace)))

(handler/defhandler ::create-setup :workbench
  (active? [active-resource] (= "collection" (some-> active-resource resource/ext)))
  (enabled? [] (and (not @baking) (disk-availability/available?)))
  (run [workspace active-resource localization]
    (let [directory (workspace/project-directory workspace)

          folder
          (if-let [path (resource/abs-path active-resource)]
            (.getParentFile (File. ^String path))
            directory)]
      (when-let [file (dialogs/make-new-file-dialog directory folder "Surface GI" "surfacegi" localization)]
        (try
          (create-setup! workspace active-resource file)
          (catch IOException error
            (dialogs/make-info-dialog
              localization
              {:title "Surface GI"
               :header "Could not create the Surface GI resource"
               :content (if (instance? FileAlreadyExistsException error)
                          "This file already exists. Choose another name."
                          (ex-message error))})))))))

(handler/defhandler ::edit-selection :workbench
  (active? [user-data] (:node-id user-data))
  (enabled? [] (and (not @baking) (disk-availability/available?)))
  (run [user-data app-view prefs localization project]
    (let [{:keys [node-id action label]} user-data]
      (if (= :open action)
        (app-view/open-resource! app-view prefs localization project (resource-node/resource node-id))
        (let [descriptor (g/node-value node-id :descriptor)
              updated (apply-selection descriptor user-data)]
          (when (not= descriptor updated)
            (g/transact
              [(g/operation-label (str "Surface GI – " label))
               (g/set-property node-id :descriptor updated)])))))))

(handler/register! ::selection-menus
  :menus {:editor.outline-view/context-menu-end [{:label "Surface GI" :command ::configure}]
          :editor.scene-selection/context-menu-end [{:label "Surface GI" :command ::configure}]})

(defn- host-command! [operation directory]
  (Reflector/invokeStaticMethod
    ^Class (workspace/load-class! "com.defold.extension.pipeline.HostInstaller")
    ^String operation
    (object-array [directory])))

(defn- install-request [workspace]
  (let [directory (.getAbsolutePath (workspace/project-directory workspace))]
    (when-let [[platform version previous] (host-command! "installRequest" directory)]
      (let [suffix (if (string/ends-with? platform "-win32") ".exe" "")

            path
            (str "/lightbaker/plugins/bin/" platform "/lightmap-bake" suffix)]
        (when-not (workspace/find-resource workspace path)
          {:platform platform :version version :previous previous})))))

(defn- prepare-operation [localization workspace {:keys [operation] :as options}]
  (if-let [{:keys [platform version previous]}
           (and (#{"--bake" "--enable" :install-host} operation)
                (install-request workspace))]
    (when (dialogs/make-confirmation-dialog
            localization
            {:title "Lightbaker"
             :header (if previous "Update the native Lightbaker tool?" "Install Lightbaker for this computer?")
             :content (str "This project needs native baker " version " for " platform ". "
                           (when previous (str "The last installed version was " previous ". "))
                           "Download it from GitHub, verify its checksum and install it in this project?"
                           (when-not (= :install-host operation) " Baking will continue automatically."))
             :buttons [{:text "Cancel" :cancel-button true}
                       {:text (if previous "Update and Continue" "Install and Continue")
                        :default-button true
                        :result true}]})
      (assoc options :install-host true))
    options))

(defn- run-operation! [workspace changes-view path {:keys [operation progress-label install-host]}]
  (let [directory (.getAbsolutePath (workspace/project-directory workspace))

        message
        (localization/message "lightbaker.progress.surface-gi"
                              {}
                              (str progress-label " " path))]
    (app-view/render-main-task-progress! (progress/make-indeterminate message))
    (future
      (try
        (when (or install-host (= :install-host operation))
          (console/append-console-line! (host-command! "install" directory)))
        (when-not (= :install-host operation)
          (let [report (invoke-operation! directory path operation)]
            (run! console/append-console-line! (string/split-lines report))))
        (when-not (= "--inspect" operation)
          (ui/run-later
            (disk/async-reload! (app-view/make-render-task-progress :resource-sync)
                                workspace [] changes-view)))
        (catch Throwable error
          (let [label
                (if (= :install-host operation)
                  "Lightbaker host install"
                  (str "Surface GI " path))

                message (or (ex-message error) (str error))]
            (run! (partial console/append-console-entry! :extension-error)
                  (string/split-lines (str label " — " message)))))
        (finally
          (app-view/render-main-task-progress! progress/done)
          (reset! baking false))))))

;; Keep the manual setup command available in the source project.
(handler/defhandler ::install-host :global
  (active? [selection selection-context workspace]
    (and (= :asset-browser selection-context)
         (= 1 (count selection))
         (= "/game.project" (resource/proj-path (first selection)))
         (.isFile (File. (workspace/project-directory workspace)
                         "lightbaker/plugins/share/pluginLightbakerExt.jar"))))
  (enabled? []
    (and (not @baking) (disk-availability/available?)))
  (run [workspace changes-view localization]
    (when-let [options (prepare-operation localization workspace {:operation :install-host :progress-label "Installing"})]
      (when (compare-and-set! baking false true)
        (run-operation! workspace changes-view "Lightbaker host tool" options)))))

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
  (run [selection app-view changes-view project prefs workspace user-data localization]
    (let [path (resource/proj-path (first selection))
          options (prepare-operation localization workspace user-data)]
      (when (and options (compare-and-set! baking false true))
        (app-view/async-save!
          app-view changes-view project prefs project/dirty-save-data
          (fn after-save! [successful _render-reload-progress! _render-save-progress!]
            (if successful
              (run-operation! workspace changes-view path options)
              (reset! baking false))))))))

(handler/register-menu! ::bake-menu :editor.asset-browser/context-menu-end
  [{:label "Install Lightbaker Host Tool"
    :command ::install-host}
   {:label "Preview Surface GI Setup"
    :command ::bake
    :user-data {:operation "--inspect" :progress-label "Previewing Surface GI"}}
   {:label "Bake Surface GI"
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
      :sanitize-fn read-descriptor
      :pb-encode-fn write-descriptor
      :load-fn load-surface-gi
      :template "/lightbaker/editor/resources/templates/template.surfacegi"
      :icon "icons/32/Icons_21-Light.png"
      :category (localization/message "resource.category.lights")
      :view-types [:cljfx-form-view :text]
      :view-opts {})))
