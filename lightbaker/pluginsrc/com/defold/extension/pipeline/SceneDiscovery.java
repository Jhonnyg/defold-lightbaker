// Copyright 2020-2026 The Defold Foundation
// Copyright 2014-2020 King
// Copyright 2009-2014 Ragnar Svensson, Christian Murray
// Licensed under the Defold License version 1.0 (the "License"); you may not use
// this file except in compliance with the License.
//
// You may obtain a copy of the License, together with FAQs at
// https://www.defold.com/license
//
// Unless required by applicable law or agreed to in writing, software distributed
// under the License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
// CONDITIONS OF ANY KIND, either express or implied. See the License for the
// specific language governing permissions and limitations under the License.

package com.defold.extension.pipeline;

import java.io.IOException;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.Comparator;
import java.util.Deque;
import java.util.HashMap;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.regex.Pattern;

import javax.vecmath.Matrix4d;
import javax.vecmath.Quat4d;
import javax.vecmath.Vector3d;

import com.defold.lightbaker.proto.LightmapDDF.LightmapDesc;
import com.defold.lightbaker.proto.LightmapDDF.MaterialOverride;
import com.defold.lightbaker.proto.ProbeVolumeDDF.ProbeVolumeDesc;
import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.Project;
import com.dynamo.bob.fs.IResource;
import com.dynamo.bob.pipeline.ProtoUtil;
import com.dynamo.gameobject.proto.GameObject.CollectionDesc;
import com.dynamo.gameobject.proto.GameObject.CollectionInstanceDesc;
import com.dynamo.gameobject.proto.GameObject.ComponentDesc;
import com.dynamo.gameobject.proto.GameObject.EmbeddedComponentDesc;
import com.dynamo.gameobject.proto.GameObject.EmbeddedInstanceDesc;
import com.dynamo.gameobject.proto.GameObject.InstanceDesc;
import com.dynamo.gameobject.proto.GameObject.PrototypeDesc;
import com.dynamo.gamesys.proto.DataProto.Data;
import com.dynamo.proto.DdfMath.Point3;
import com.dynamo.proto.DdfMath.Quat;
import com.dynamo.proto.DdfMath.Vector3One;
import com.dynamo.proto.DdfStruct.ListValue;
import com.dynamo.proto.DdfStruct.Struct;
import com.dynamo.proto.DdfStruct.Value;
import com.google.protobuf.Message;
import com.google.protobuf.TextFormat;
import com.google.protobuf.UninitializedMessageException;

/**
 * Collection traversal and supported component discovery.
 *
 * Model entries remain lightweight traversal results for the later model
 * extraction item. Lights use Defold's existing Data message rather than a
 * second light representation and can be copied into BakeScene by a later
 * pipeline stage.
 */
public final class SceneDiscovery {
    private static final Set<String> LIGHT_TYPES = Collections.unmodifiableSet(
            new HashSet<>(Arrays.asList(
                    "point_light",
                    "directional_light",
                    "spot_light",
                    "ambient_light")));
    private static final double MAX_LIGHT_CONE_ANGLE_DEGREES = 180.0;

    private SceneDiscovery() {
    }

    public static final class ModelReference {
        private final String componentPath;
        private final String resourcePath;
        private final String embeddedData;
        private final float[] worldTransform;

        private ModelReference(
                String componentPath,
                String resourcePath,
                String embeddedData,
                Matrix4d worldTransform) {
            this.componentPath = componentPath;
            this.resourcePath = resourcePath;
            this.embeddedData = embeddedData;
            this.worldTransform = toColumnMajor(worldTransform);
        }

        public String getComponentPath() {
            return componentPath;
        }

        /** Empty for an embedded model component. */
        public String getResourcePath() {
            return resourcePath;
        }

        /** Empty for a referenced .model component. */
        public String getEmbeddedData() {
            return embeddedData;
        }

        public float[] getWorldTransform() {
            return worldTransform.clone();
        }
    }

    public static final class LightInstance {
        private final String componentPath;
        private final String resourcePath;
        private final String lightType;
        private final Data light;
        private final float[] worldTransform;

        private LightInstance(
                String componentPath,
                String resourcePath,
                String lightType,
                Data light,
                Matrix4d worldTransform) {
            this.componentPath = componentPath;
            this.resourcePath = resourcePath;
            this.lightType = lightType;
            this.light = light;
            this.worldTransform = toColumnMajor(worldTransform);
        }

        public String getComponentPath() {
            return componentPath;
        }

        /** Empty for an embedded light component. */
        public String getResourcePath() {
            return resourcePath;
        }

        public String getLightType() {
            return lightType;
        }

        /** The normalized engine Data payload, including light/type tags. */
        public Data getLight() {
            return light;
        }

        public float[] getWorldTransform() {
            return worldTransform.clone();
        }
    }

    public static final class Result {
        private final List<ModelReference> modelReferences;
        private final List<LightInstance> lights;
        private final List<IResource> dependencies;

        private Result(
                List<ModelReference> modelReferences,
                List<LightInstance> lights,
                List<IResource> dependencies) {
            this.modelReferences = Collections.unmodifiableList(
                    new ArrayList<>(modelReferences));
            this.lights = Collections.unmodifiableList(new ArrayList<>(lights));
            this.dependencies = Collections.unmodifiableList(new ArrayList<>(dependencies));
        }

        public List<ModelReference> getModelReferences() {
            return modelReferences;
        }

        public List<LightInstance> getLights() {
            return lights;
        }

        /** Source resources read while traversing the collection hierarchy. */
        public List<IResource> getDependencies() {
            return dependencies;
        }

    }

    private static final class GameObjectNode {
        private final String id;
        private final List<String> children;
        private final String prototypePath;
        private final String embeddedPrototype;
        private final Matrix4d localTransform;

        private GameObjectNode(
                String id,
                List<String> children,
                String prototypePath,
                String embeddedPrototype,
                Matrix4d localTransform) {
            this.id = id;
            this.children = children;
            this.prototypePath = prototypePath;
            this.embeddedPrototype = embeddedPrototype;
            this.localTransform = localTransform;
        }
    }

    private static final class Scanner {
        private final Project project;
        private final IResource owner;
        private final List<Pattern> includes;
        private final List<Pattern> excludes;
        private boolean preserveModelOrder;
        private final List<ModelReference> modelReferences = new ArrayList<>();
        private final List<LightInstance> lights = new ArrayList<>();
        private final Map<String, IResource> dependencies = new LinkedHashMap<>();
        private final Set<String> componentPaths = new HashSet<>();
        private final Deque<String> collectionStack = new ArrayDeque<>();

        private Scanner(Project project, IResource owner, LightmapDesc descriptor)
                throws CompileExceptionError {
            this(
                    project,
                    owner,
                    descriptor.getIncludeComponentPathsList(),
                    descriptor.getExcludeComponentPathsList());
            validateMaterialOverrides(descriptor, owner);
        }

        private Scanner(Project project, IResource owner, ProbeVolumeDesc descriptor)
                throws CompileExceptionError {
            this(
                    project,
                    owner,
                    descriptor.getIncludeComponentPathsList(),
                    descriptor.getExcludeComponentPathsList());
        }

        private Scanner(
                Project project,
                IResource owner,
                List<String> includePatterns,
                List<String> excludePatterns) throws CompileExceptionError {
            this.project = project;
            this.owner = owner;
            this.includes = compilePatterns(
                    includePatterns,
                    "include_component_paths",
                    owner);
            this.excludes = compilePatterns(
                    excludePatterns,
                    "exclude_component_paths",
                    owner);
        }

        private Result scan(LightmapDesc descriptor) throws IOException, CompileExceptionError {
            return scan(descriptor.getCollection());
        }

        private Result scan(ProbeVolumeDesc descriptor) throws IOException, CompileExceptionError {
            return scan(descriptor.getCollection());
        }

        private Result scan(String collectionPath) throws IOException, CompileExceptionError {
            IResource collection = requireResource(collectionPath, "collection");
            requireExtension(collection.getPath(), ".collection", "collection");
            scanCollection(collection, "", identity());

            Comparator<ModelReference> modelOrder =
                    Comparator.comparing(ModelReference::getComponentPath);
            Comparator<LightInstance> lightOrder = Comparator.comparing(LightInstance::getComponentPath);
            if (!preserveModelOrder) {
                modelReferences.sort(modelOrder);
            }
            lights.sort(lightOrder);
            List<IResource> sortedDependencies = new ArrayList<>(dependencies.values());
            sortedDependencies.sort(Comparator.comparing(IResource::getPath));
            return new Result(modelReferences, lights, sortedDependencies);
        }

        private void scanCollection(IResource resource, String pathPrefix, Matrix4d parentTransform)
                throws IOException, CompileExceptionError {
            String resourcePath = canonicalResourcePath(resource.getPath());
            if (collectionStack.contains(resourcePath)) {
                List<String> cycle = new ArrayList<>(collectionStack);
                cycle.add(resourcePath);
                throw error("Collection cycle detected: " + String.join(" -> ", cycle));
            }

            collectionStack.addLast(resourcePath);
            CollectionDesc.Builder builder = CollectionDesc.newBuilder();
            mergeResource(resource, builder, "collection");
            CollectionDesc collection = buildMessage(builder, "collection " + resourcePath);

            scanGameObjects(collection, pathPrefix, parentTransform);

            List<CollectionInstanceDesc> collectionInstances =
                    new ArrayList<>(collection.getCollectionInstancesList());
            collectionInstances.sort(Comparator.comparing(CollectionInstanceDesc::getId));
            for (CollectionInstanceDesc instance : collectionInstances) {
                validateId(instance.getId(), "collection instance");
                IResource child = requireResource(instance.getCollection(), "collection instance");
                requireExtension(child.getPath(), ".collection", "collection instance");
                Matrix4d world = multiply(parentTransform, transform(
                        instance.getPosition(),
                        instance.getRotation(),
                        scale(instance.hasScale3(), instance.getScale3(), instance.getScale())));
                scanCollection(child, pathPrefix + instance.getId() + "/", world);
            }
            collectionStack.removeLast();
        }

        private void scanGameObjects(
                CollectionDesc collection,
                String pathPrefix,
                Matrix4d collectionTransform) throws IOException, CompileExceptionError {
            Map<String, GameObjectNode> nodes = new LinkedHashMap<>();
            for (InstanceDesc instance : collection.getInstancesList()) {
                addNode(nodes, new GameObjectNode(
                        instance.getId(),
                        instance.getChildrenList(),
                        instance.getPrototype(),
                        null,
                        transform(
                                instance.getPosition(),
                                instance.getRotation(),
                                scale(instance.hasScale3(), instance.getScale3(), instance.getScale()))));
            }
            for (EmbeddedInstanceDesc instance : collection.getEmbeddedInstancesList()) {
                addNode(nodes, new GameObjectNode(
                        instance.getId(),
                        instance.getChildrenList(),
                        null,
                        instance.getData(),
                        transform(
                                instance.getPosition(),
                                instance.getRotation(),
                                scale(instance.hasScale3(), instance.getScale3(), instance.getScale()))));
            }

            Map<String, String> parents = new HashMap<>();
            for (GameObjectNode node : nodes.values()) {
                for (String child : node.children) {
                    if (!nodes.containsKey(child)) {
                        throw error(String.format(
                                "Game object '%s' references missing child '%s'",
                                node.id,
                                child));
                    }
                    String previousParent = parents.put(child, node.id);
                    if (previousParent != null) {
                        throw error(String.format(
                                "Game object '%s' has multiple parents: '%s' and '%s'",
                                child,
                                previousParent,
                                node.id));
                    }
                }
            }

            List<String> roots = new ArrayList<>();
            for (String id : nodes.keySet()) {
                if (!parents.containsKey(id)) {
                    roots.add(id);
                }
            }
            if (!preserveModelOrder) {
                Collections.sort(roots);
            }
            Set<String> visited = new HashSet<>();
            Set<String> visiting = new HashSet<>();
            for (String root : roots) {
                scanGameObjectNode(
                        nodes,
                        nodes.get(root),
                        pathPrefix,
                        collectionTransform,
                        visiting,
                        visited);
            }
            if (visited.size() != nodes.size()) {
                List<String> cycle = new ArrayList<>();
                for (String id : nodes.keySet()) {
                    if (!visited.contains(id)) {
                        cycle.add(id);
                    }
                }
                Collections.sort(cycle);
                throw error("Game object hierarchy cycle detected among: " + String.join(", ", cycle));
            }
        }

        private void addNode(Map<String, GameObjectNode> nodes, GameObjectNode node)
                throws CompileExceptionError {
            validateId(node.id, "game object");
            if (nodes.put(node.id, node) != null) {
                throw error("Duplicate game object id: " + node.id);
            }
        }

        private void scanGameObjectNode(
                Map<String, GameObjectNode> nodes,
                GameObjectNode node,
                String pathPrefix,
                Matrix4d parentTransform,
                Set<String> visiting,
                Set<String> visited) throws IOException, CompileExceptionError {
            if (!visiting.add(node.id)) {
                throw error("Game object hierarchy cycle detected at: " + node.id);
            }

            Matrix4d world = multiply(parentTransform, node.localTransform);
            String gameObjectPath = "/" + pathPrefix + node.id;
            PrototypeDesc prototype;
            if (node.prototypePath != null) {
                IResource prototypeResource = requireResource(node.prototypePath, "prototype");
                requireExtension(prototypeResource.getPath(), ".go", "prototype");
                PrototypeDesc.Builder prototypeBuilder = PrototypeDesc.newBuilder();
                mergeResource(prototypeResource, prototypeBuilder, "prototype");
                prototype = buildMessage(
                        prototypeBuilder,
                        "prototype " + prototypeResource.getPath());
            } else {
                PrototypeDesc.Builder prototypeBuilder = PrototypeDesc.newBuilder();
                mergeText(node.embeddedPrototype, prototypeBuilder, "embedded game object " + gameObjectPath);
                prototype = buildMessage(prototypeBuilder, "embedded game object " + gameObjectPath);
            }
            scanPrototype(prototype, gameObjectPath, world);

            List<String> children = new ArrayList<>(node.children);
            Collections.sort(children);
            for (String child : children) {
                scanGameObjectNode(
                        nodes,
                        nodes.get(child),
                        pathPrefix,
                        world,
                        visiting,
                        visited);
            }
            visiting.remove(node.id);
            visited.add(node.id);
        }

        private void scanPrototype(
                PrototypeDesc prototype,
                String gameObjectPath,
                Matrix4d gameObjectTransform) throws IOException, CompileExceptionError {
            List<ComponentDesc> components = new ArrayList<>(prototype.getComponentsList());
            components.sort(Comparator.comparing(ComponentDesc::getId));
            for (ComponentDesc component : components) {
                validateId(component.getId(), "component");
                String sourcePath = canonicalResourcePath(component.getComponent());
                String type = extensionWithoutDot(sourcePath);
                if (!type.equals("model") && !LIGHT_TYPES.contains(type)) {
                    continue;
                }
                IResource source = requireResource(sourcePath, "component");
                Matrix4d world = multiply(gameObjectTransform, transform(
                        component.getPosition(),
                        component.getRotation(),
                        component.getScale()));
                scanComponent(
                        gameObjectPath + "#" + component.getId(),
                        sourcePath,
                        type,
                        null,
                        source,
                        world);
            }

            List<EmbeddedComponentDesc> embedded =
                    new ArrayList<>(prototype.getEmbeddedComponentsList());
            embedded.sort(Comparator.comparing(EmbeddedComponentDesc::getId));
            for (EmbeddedComponentDesc component : embedded) {
                validateId(component.getId(), "embedded component");
                String type = component.getType().toLowerCase(Locale.ROOT);
                if (!type.equals("model") && !LIGHT_TYPES.contains(type)) {
                    continue;
                }
                Matrix4d world = multiply(gameObjectTransform, transform(
                        component.getPosition(),
                        component.getRotation(),
                        component.getScale()));
                scanComponent(
                        gameObjectPath + "#" + component.getId(),
                        "",
                        type,
                        component.getData(),
                        null,
                        world);
            }
        }

        private void scanComponent(
                String componentPath,
                String resourcePath,
                String type,
                String embeddedData,
                IResource resource,
                Matrix4d worldTransform) throws IOException, CompileExceptionError {
            if (!componentPaths.add(componentPath)) {
                throw error("Duplicate component path: " + componentPath);
            }

            if (type.equals("model")) {
                if (!isIncludedModel(componentPath, includes, excludes)) {
                    return;
                }
                modelReferences.add(new ModelReference(
                        componentPath,
                        resourcePath,
                        embeddedData == null ? "" : embeddedData,
                        worldTransform));
                return;
            }

            Data.Builder lightBuilder = Data.newBuilder();
            if (resource != null) {
                mergeResource(resource, lightBuilder, type);
            } else {
                mergeText(embeddedData, lightBuilder, "embedded " + type + " " + componentPath);
            }
            Data light = normalizeLight(lightBuilder, type, componentPath);
            lights.add(new LightInstance(
                    componentPath,
                    resourcePath,
                    type,
                    light,
                    worldTransform));
        }

        private IResource requireResource(String path, String field) throws CompileExceptionError {
            String canonical = canonicalResourcePath(path);
            if (canonical.isEmpty()) {
                throw error("Missing resource path for " + field);
            }
            IResource resource = project.getResource(canonical);
            if (!resource.exists()) {
                throw error(String.format("Missing %s resource: '%s'", field, canonical));
            }
            dependencies.put(canonicalResourcePath(resource.getPath()), resource);
            return resource;
        }

        private void requireExtension(String path, String extension, String field)
                throws CompileExceptionError {
            if (!path.toLowerCase(Locale.ROOT).endsWith(extension)) {
                throw error(String.format(
                        "%s must reference a %s resource: '%s'",
                        field,
                        extension,
                        path));
            }
        }

        private void validateId(String id, String kind) throws CompileExceptionError {
            if (id.isEmpty() || id.indexOf('/') >= 0 || id.indexOf('#') >= 0) {
                throw error(String.format("Invalid %s id: '%s'", kind, id));
            }
        }

        private CompileExceptionError error(String message) {
            return new CompileExceptionError(owner, 0, message);
        }

        private void mergeResource(IResource resource, Message.Builder builder, String kind)
                throws IOException, CompileExceptionError {
            try {
                ProtoUtil.merge(resource, builder);
            } catch (IOException | CompileExceptionError exception) {
                throw exception;
            } catch (RuntimeException exception) {
                throw error("Unable to parse " + kind + " resource '" + resource.getPath()
                        + "': " + exception.getMessage());
            }
        }

        private void mergeText(String text, Message.Builder builder, String context)
                throws CompileExceptionError {
            try {
                TextFormat.merge(text, builder);
            } catch (TextFormat.ParseException exception) {
                throw error("Unable to parse " + context + ": " + exception.getMessage());
            }
        }

        @SuppressWarnings("unchecked")
        private <T extends Message> T buildMessage(Message.Builder builder, String context)
                throws CompileExceptionError {
            try {
                return (T) builder.build();
            } catch (UninitializedMessageException exception) {
                throw error("Invalid " + context + ": " + exception.getMessage());
            }
        }

        private Data normalizeLight(Data.Builder builder, String type, String componentPath)
                throws CompileExceptionError {
            if (!builder.hasData() || builder.getData().getKindCase() != Value.KindCase.STRUCT) {
                throw error("Light " + componentPath + " must contain a struct payload");
            }
            Struct.Builder structBuilder = builder.getDataBuilder().getStructBuilder();
            Struct struct = structBuilder.build();
            Value colorValue = requiredField(struct, "color", componentPath);
            if (colorValue.getKindCase() != Value.KindCase.LIST) {
                throw error("Light " + componentPath + " field 'color' must be a list");
            }
            ListValue color = colorValue.getList();
            if (color.getValuesCount() != 3) {
                throw error("Light " + componentPath + " field 'color' must contain 3 numbers");
            }
            for (Value value : color.getValuesList()) {
                if (value.getKindCase() != Value.KindCase.NUMBER) {
                    throw error("Light " + componentPath + " field 'color' must contain only numbers");
                }
            }

            setNumber(structBuilder, "intensity", Math.max(
                    0.0,
                    requiredNumber(struct, "intensity", componentPath)));
            if (type.equals("point_light") || type.equals("spot_light")) {
                setNumber(structBuilder, "range", Math.max(
                        0.0,
                        requiredNumber(struct, "range", componentPath)));
            }
            if (type.equals("spot_light")) {
                double outerDegrees = clamp(
                        requiredNumber(struct, "outer_cone_angle", componentPath),
                        0.0,
                        MAX_LIGHT_CONE_ANGLE_DEGREES);
                double innerDegrees = clamp(
                        requiredNumber(struct, "inner_cone_angle", componentPath),
                        0.0,
                        outerDegrees);
                setNumber(structBuilder, "inner_cone_angle", Math.toRadians(innerDegrees));
                setNumber(structBuilder, "outer_cone_angle", Math.toRadians(outerDegrees));
            }

            builder.clearTags();
            builder.addTags("light");
            builder.addTags(type);
            return buildMessage(builder, "light " + componentPath);
        }

        private Value requiredField(Struct struct, String name, String componentPath)
                throws CompileExceptionError {
            Value value = struct.getFieldsMap().get(name);
            if (value == null) {
                throw error("Light " + componentPath + " is missing field '" + name + "'");
            }
            return value;
        }

        private double requiredNumber(Struct struct, String name, String componentPath)
                throws CompileExceptionError {
            Value value = requiredField(struct, name, componentPath);
            if (value.getKindCase() != Value.KindCase.NUMBER) {
                throw error("Light " + componentPath + " field '" + name + "' must be a number");
            }
            return value.getNumber();
        }
    }

    // Transfer patch IDs follow first material use in authored traversal order.
    static Result scanForTransfer(Project project, IResource owner, String collection,
                                  List<String> includes, List<String> excludes)
            throws IOException, CompileExceptionError {
        Scanner scanner = new Scanner(project, owner, includes, excludes);
        scanner.preserveModelOrder = true;
        return scanner.scan(collection);
    }

    public static Result scan(Project project, IResource owner, LightmapDesc descriptor)
            throws IOException, CompileExceptionError {
        return new Scanner(project, owner, descriptor).scan(descriptor);
    }

    public static Result scan(Project project, IResource owner, ProbeVolumeDesc descriptor)
            throws IOException, CompileExceptionError {
        return new Scanner(project, owner, descriptor).scan(descriptor);
    }

    /** Segment-aware path matching used by collection filters. */
    public static boolean matches(String pattern, String componentPath) {
        return compilePatternUnchecked(pattern).matcher(componentPath).matches();
    }

    static List<Pattern> compilePatterns(
            List<String> patterns,
            String field,
            IResource owner) throws CompileExceptionError {
        List<Pattern> compiled = new ArrayList<>();
        Set<String> unique = new HashSet<>();
        for (String pattern : patterns) {
            if (pattern.isEmpty() || pattern.charAt(0) != '/' || pattern.contains("//")) {
                throw new CompileExceptionError(
                        owner,
                        0,
                        String.format("Invalid %s pattern: '%s'", field, pattern));
            }
            if (!unique.add(pattern)) {
                throw new CompileExceptionError(
                        owner,
                        0,
                        String.format("Duplicate %s pattern: '%s'", field, pattern));
            }
            compiled.add(compilePatternUnchecked(pattern));
        }
        return compiled;
    }

    private static Pattern compilePatternUnchecked(String glob) {
        StringBuilder regex = new StringBuilder("^");
        for (int index = 0; index < glob.length(); index++) {
            char character = glob.charAt(index);
            if (character == '*') {
                if (index + 1 < glob.length() && glob.charAt(index + 1) == '*') {
                    regex.append(".*");
                    index++;
                } else {
                    regex.append("[^/]*");
                }
            } else {
                if ("\\.[]{}()+-^$|?".indexOf(character) >= 0) {
                    regex.append('\\');
                }
                regex.append(character);
            }
        }
        regex.append('$');
        return Pattern.compile(regex.toString());
    }

    static boolean isIncludedModel(String componentPath, List<Pattern> includes, List<Pattern> excludes) {
        boolean included = includes.isEmpty() || matchesAny(includes, componentPath);
        return included && !matchesAny(excludes, componentPath);
    }

    static boolean matchesAny(List<Pattern> patterns, String path) {
        for (Pattern pattern : patterns) {
            if (pattern.matcher(path).matches()) {
                return true;
            }
        }
        return false;
    }

    private static void validateMaterialOverrides(LightmapDesc descriptor, IResource owner)
            throws CompileExceptionError {
        Set<String> targets = new HashSet<>();
        for (MaterialOverride override : descriptor.getMaterialOverridesList()) {
            if (override.getComponentPath().isEmpty()
                    || override.getComponentPath().charAt(0) != '/') {
                throw new CompileExceptionError(
                        owner,
                        0,
                        "Material override component_path must start with '/': "
                                + override.getComponentPath());
            }
            String target = override.getComponentPath() + "\u0000" + override.getMaterialSlot();
            if (!targets.add(target)) {
                throw new CompileExceptionError(
                        owner,
                        0,
                        "Duplicate material override target: " + override.getComponentPath()
                                + (override.hasMaterialSlot()
                                        ? " (" + override.getMaterialSlot() + ")"
                                        : ""));
            }
            validateVectorLength(owner, "base_color", override.getBaseColorCount(), 4);
            validateVectorLength(owner, "emissive_color", override.getEmissiveColorCount(), 3);
        }
    }

    private static void validateVectorLength(
            IResource owner,
            String field,
            int actual,
            int expected) throws CompileExceptionError {
        if (actual != 0 && actual != expected) {
            throw new CompileExceptionError(
                    owner,
                    0,
                    String.format("%s must contain exactly %d values when present", field, expected));
        }
    }

    private static String canonicalResourcePath(String path) {
        if (path == null || path.isEmpty()) {
            return "";
        }
        return path.charAt(0) == '/' ? path : "/" + path;
    }

    private static String extensionWithoutDot(String path) {
        int dot = path.lastIndexOf('.');
        return dot < 0 ? "" : path.substring(dot + 1).toLowerCase(Locale.ROOT);
    }

    private static Matrix4d identity() {
        Matrix4d matrix = new Matrix4d();
        matrix.setIdentity();
        return matrix;
    }

    private static Matrix4d multiply(Matrix4d left, Matrix4d right) {
        Matrix4d result = new Matrix4d();
        result.mul(left, right);
        return result;
    }

    private static Matrix4d transform(Point3 position, Quat rotation, Vector3One scale) {
        Quat4d quaternion = new Quat4d(
                rotation.getX(),
                rotation.getY(),
                rotation.getZ(),
                rotation.getW());
        double quaternionLengthSquared = quaternion.x * quaternion.x
                + quaternion.y * quaternion.y
                + quaternion.z * quaternion.z
                + quaternion.w * quaternion.w;
        if (quaternionLengthSquared == 0.0) {
            quaternion.set(0.0, 0.0, 0.0, 1.0);
        } else {
            quaternion.normalize();
        }
        Matrix4d rotationMatrix = new Matrix4d();
        rotationMatrix.set(quaternion);
        Matrix4d scaleMatrix = new Matrix4d();
        scaleMatrix.setIdentity();
        scaleMatrix.m00 = scale.getX();
        scaleMatrix.m11 = scale.getY();
        scaleMatrix.m22 = scale.getZ();
        rotationMatrix.mul(scaleMatrix);
        rotationMatrix.setTranslation(new Vector3d(
                position.getX(),
                position.getY(),
                position.getZ()));
        return rotationMatrix;
    }

    private static Vector3One scale(boolean hasScale3, Vector3One scale3, float uniformScale) {
        if (hasScale3) {
            return scale3;
        }
        return Vector3One.newBuilder()
                .setX(uniformScale)
                .setY(uniformScale)
                .setZ(uniformScale)
                .build();
    }

    private static float[] toColumnMajor(Matrix4d matrix) {
        return new float[] {
            (float) matrix.m00, (float) matrix.m10, (float) matrix.m20, (float) matrix.m30,
            (float) matrix.m01, (float) matrix.m11, (float) matrix.m21, (float) matrix.m31,
            (float) matrix.m02, (float) matrix.m12, (float) matrix.m22, (float) matrix.m32,
            (float) matrix.m03, (float) matrix.m13, (float) matrix.m23, (float) matrix.m33
        };
    }

    private static void setNumber(Struct.Builder builder, String name, double value) {
        builder.putFields(name, Value.newBuilder().setNumber(value).build());
    }

    private static double clamp(double value, double minimum, double maximum) {
        return Math.max(minimum, Math.min(maximum, value));
    }
}
