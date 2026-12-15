components {
  id: "model"
  component: "/fixtures/minimal/probe_receiver.model"
}
components {
  id: "body"
  component: "/fixtures/gallery/ball.collisionobject"
}
components {
  id: "probes"
  component: "/lightbaker/assets/probe_volume_receiver.script"
  properties {
    id: "probevolume"
    value: "/fixtures/gallery/gallery.probevolumec"
    type: PROPERTY_TYPE_HASH
  }
}
