# Bob plugin

Defold loads `pluginLightbakerExt.jar` from this directory. The plugin
reads collections, models, materials and lights, then passes the selected
scene to the native baker. It supports lightmaps, probe volumes and
Surface GI.

If you change the Java source or schemas, run `./utils/build_pipeline_plugin.sh`
from the source checkout with `DYNAMO_HOME` set. Reopen the project to use the
new plugin. Keep the JAR and native tool from the same build.
