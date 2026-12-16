#include "view/popup.h"

#include "config/config.h"
#include "layer/layer_surface.h"
#include "output/output.h"
#include "scene/node.h"
#include "server/background_effect.h"
#include "server/server.h"
#include "view/view.h"
#include "wlr.h"

#include <cassert>
#include <utility>
#include <vector>

extern "C" {
#include <umbrielfx/render/effect.h>
}

namespace umbriel {

  namespace {

    struct SnapshotCopy {
      wlr_scene_tree* dest = nullptr;
      // Each copied buffer by its source, so a blur's transparency mask can follow its buffer into the copy.
      std::vector<std::pair<const wlr_scene_buffer*, wlr_scene_buffer*>> buffers;
      std::vector<std::pair<wlr_scene_blur*, const wlr_scene_buffer*>> masks;
      int copied = 0;
    };

    void copyClip(wlr_scene_node* copy, const wlr_scene_node* source) {
      if (const pixman_region32_t* clip = wlr_scene_node_get_clip_region(source)) {
        wlr_scene_node_set_clip_region(copy, clip);
      }
    }

    // Copy the enabled buffers and blur nodes under `node` into the snapshot, flattened at (x, y): their offset from
    // the popup's own tree.
    void copyForSnapshot(SnapshotCopy& c, wlr_scene_node* node, int x, int y) {
      if (!node->enabled) {
        return;
      }
      if (node->type == WLR_SCENE_NODE_TREE) {
        wlr_scene_node* child = nullptr;
        wl_list_for_each(child, &wlr_scene_tree_from_node(node)->children, link) {
          copyForSnapshot(c, child, x + child->x, y + child->y);
        }
      } else if (node->type == WLR_SCENE_NODE_BUFFER) {
        wlr_scene_buffer* src = wlr_scene_buffer_from_node(node);
        if (src->buffer == nullptr) {
          return;
        }
        wlr_scene_buffer* copy = wlr_scene_buffer_create(c.dest, src->buffer);
        if (copy == nullptr) {
          return;
        }
        wlr_scene_node_set_position(&copy->node, x, y);
        if (src->dst_width > 0 && src->dst_height > 0) {
          wlr_scene_buffer_set_dest_size(copy, src->dst_width, src->dst_height);
        }
        if (src->src_box.width > 0 && src->src_box.height > 0) {
          wlr_scene_buffer_set_source_box(copy, &src->src_box);
        }
        wlr_scene_buffer_set_transform(copy, src->transform);
        wlr_scene_buffer_set_corner_radii(copy, src->corners);
        wlr_scene_buffer_set_corner_box(copy, &src->corner_box);
        wlr_scene_buffer_set_opacity(copy, src->opacity);
        wlr_scene_buffer_copy_color(copy, src);
        copyClip(&copy->node, node);
        c.buffers.emplace_back(src, copy);
        ++c.copied;
      } else if (node->type == WLR_SCENE_NODE_BLUR) {
        // The blur goes too, or the fading menu would lose its frosted backdrop on the first frame.
        wlr_scene_blur* src = wlr_scene_blur_from_node(node);
        wlr_scene_blur* copy = wlr_scene_blur_create(c.dest, src->width, src->height);
        if (copy == nullptr) {
          return;
        }
        wlr_scene_node_set_position(&copy->node, x, y);
        wlr_scene_blur_set_corner_radii(copy, src->corners);
        wlr_scene_blur_set_clipped_region(copy, src->clipped_region);
        wlr_scene_blur_set_strength(copy, src->strength);
        wlr_scene_blur_set_alpha(copy, src->alpha);
        wlr_scene_blur_set_ignore_alpha(copy, src->ignore_alpha);
        wlr_scene_blur_set_should_only_blur_bottom_layer(copy, src->should_only_blur_bottom_layer);
        copyClip(&copy->node, node);
        if (const wlr_scene_buffer* mask = wlr_scene_blur_get_transparency_mask_source(src)) {
          c.masks.emplace_back(copy, mask);
        }
      }
    }

  } // namespace

  Popup::Popup(wlr_xdg_popup* popup, wlr_scene_tree* parentTree, wlr_scene_tree* captureTree, Server* server)
      : m_popup(popup), m_server(server) {
    if (parentTree == nullptr) {
      wlr_xdg_surface* parent = wlr_xdg_surface_try_from_wlr_surface(m_popup->parent);
      assert(parent != nullptr);
      parentTree = static_cast<wlr_scene_tree*>(parent->data);
    }
    m_popup->base->data = wlr_scene_xdg_surface_create(parentTree, m_popup->base);
    if (captureTree != nullptr) {
      wlr_scene_xdg_surface_create(captureTree, m_popup->base);
    }

    m_commit.notify = onCommit;
    wl_signal_add(&m_popup->base->surface->events.commit, &m_commit);
    m_reposition.notify = onReposition;
    wl_signal_add(&m_popup->events.reposition, &m_reposition);
    m_configure.notify = onConfigure;
    wl_signal_add(&m_popup->base->events.configure, &m_configure);
    m_map.notify = onMap;
    wl_signal_add(&m_popup->base->surface->events.map, &m_map);
    m_unmap.notify = onUnmap;
    // First in line, so the close snapshot is taken before the scene helper disables the popup's tree: the scene
    // iterators skip disabled nodes.
    wl_list_insert(&m_popup->base->surface->events.unmap.listener_list, &m_unmap.link);
    m_destroy.notify = onDestroy;
    wl_signal_add(&m_popup->events.destroy, &m_destroy);
    livePopups().push_back(this);
  }

  Popup::~Popup() {
    std::erase(livePopups(), this);
    if (m_commit.link.next != nullptr) {
      wl_list_remove(&m_commit.link);
      wl_list_remove(&m_reposition.link);
      wl_list_remove(&m_configure.link);
      wl_list_remove(&m_map.link);
      wl_list_remove(&m_unmap.link);
      wl_list_remove(&m_destroy.link);
    }
  }

  void Popup::onCommit(wl_listener* listener, void* /*data*/) {
    Popup* self = wl_container_of(listener, self, m_commit); // NOLINT(modernize-use-auto)
    self->handleCommit();
  }

  void Popup::onReposition(wl_listener* listener, void* /*data*/) {
    Popup* self = wl_container_of(listener, self, m_reposition); // NOLINT(modernize-use-auto)
    self->handleReposition();
  }

  void Popup::onConfigure(wl_listener* listener, void* /*data*/) {
    Popup* self = wl_container_of(listener, self, m_configure); // NOLINT(modernize-use-auto)
    self->handleConfigure();
  }

  void Popup::onMap(wl_listener* listener, void* /*data*/) {
    Popup* self = wl_container_of(listener, self, m_map); // NOLINT(modernize-use-auto)
    self->handleMap();
  }

  void Popup::onUnmap(wl_listener* listener, void* /*data*/) {
    Popup* self = wl_container_of(listener, self, m_unmap); // NOLINT(modernize-use-auto)
    self->beginCloseAnimation();
    if (View* view = View::fromSurface(self->m_popup->parent); view != nullptr && self->m_blur.node() != nullptr) {
      view->effects().detachNodes(nullptr, nullptr, &self->m_blur.node()->node);
    }
    self->m_blur.hide();
    self->m_repositions.clear();
  }

  void Popup::onDestroy(wl_listener* listener, void* /*data*/) {
    Popup* self = wl_container_of(listener, self, m_destroy); // NOLINT(modernize-use-auto)
    self->handleDestroy();
  }

  std::vector<Popup*>& Popup::livePopups() {
    static std::vector<Popup*> popups;
    return popups;
  }

  Popup* Popup::fromSurface(wlr_surface* surface) {
    wl_listener* listener = wl_signal_get(&surface->events.commit, onCommit);
    if (listener == nullptr) {
      return nullptr;
    }
    Popup* popup = wl_container_of(listener, popup, m_commit); // NOLINT(modernize-use-auto)
    return popup;
  }

  void Popup::refreshAllBlur() {
    for (Popup* popup : livePopups()) {
      popup->updateBlur();
    }
  }

  void Popup::updateBlur() {
    auto* tree = static_cast<wlr_scene_tree*>(m_popup->base->data);
    if (tree == nullptr) {
      return;
    }
    // An unmapped popup draws nothing, so it must not blur anything either. Its window geometry outlives the unmap
    // and the host tree is not disabled, so the box checks below cannot stand in for the map state: without this,
    // the commit that drops the buffer turns the node back on, and every blur refresh keeps it on.
    if (!m_popup->base->surface->mapped) {
      m_blur.hide();
      return;
    }
    const wlr_box& geometry = m_popup->base->geometry;
    SurfaceBlurOptions blurOptions;
    if (LayerSurface* layer = LayerSurface::fromSurface(m_popup->parent)) {
      blurOptions = layer->popupBlurOptions();
    } else if (View* view = View::fromSurface(m_popup->parent)) {
      blurOptions = view->popupBlurOptions();
    }
    // A client-requested region follows the popup's own surface, like the rule. The popup surface is drawn 1:1 from
    // its geometry origin, so that box is what the blur node shows.
    const pixman_region32_t* clientRegion = m_server->backgroundEffect()->region(m_popup->base->surface);
    m_blur.update(
        tree, m_popup->base->surface, wlr_box{0, 0, geometry.width, geometry.height}, geometry, corner_radii_none(),
        nullptr, blurOptions, 1.0F, nullptr, ClientBlurRegion{.region = clientRegion, .source = geometry}
    );
  }

  void Popup::syncBackdrop() {
    if (View* view = View::fromSurface(m_popup->parent); view != nullptr && !view->effects().backdropName().empty()) {
      view->syncAnimationEffects();
    }
  }

  void Popup::handleCommit() {
    updateBlur();
    syncBackdrop();
    if (!m_popup->base->initial_commit) {
      return;
    }

    // New popups miss the parent's map/workspace-time scale notify; tell them the parent's output scale before the
    // first configure so scale-aware clients size and map input correctly from frame one.
    Output* output = nullptr;
    if (LayerSurface* layer = LayerSurface::fromSurface(m_popup->parent)) {
      output = layer->output();
    } else if (View* view = View::fromSurface(m_popup->parent)) {
      output = view->currentOutput();
    }
    if (output != nullptr) {
      wlr_xdg_surface_for_each_surface(m_popup->base, &Output::notifySurfaceScaleIter, output);
    }

    unconstrain();
  }

  void Popup::handleReposition() {
    constexpr size_t kMaxPendingRepositions = 64;
    unconstrain();
    // Clients can wait for a particular token before drawing. Preserve each request's placement and token until
    // wlroots sends its configure, then schedule the next request through the same configure path. Coalesce at the
    // tail if a client floods repositions faster than configures drain.
    if (m_repositions.size() >= kMaxPendingRepositions) {
      m_repositions.back() = m_popup->scheduled;
    } else {
      m_repositions.push_back(m_popup->scheduled);
    }
    m_popup->scheduled = m_repositions.front();
  }

  void Popup::handleConfigure() {
    if (m_repositions.empty()) {
      return;
    }
    m_repositions.pop_front();
    if (!m_repositions.empty()) {
      m_popup->scheduled = m_repositions.front();
      unconstrain();
    }
  }

  void Popup::unconstrain() {
    if (LayerSurface* layer = LayerSurface::fromSurface(m_popup->parent)) {
      layer->unconstrainPopup(m_popup);
    } else if (View* view = View::fromSurface(m_popup->parent)) {
      view->unconstrainPopup(m_popup);
    }
    // Unconstraining schedules the configure, but it is skipped while the parent is not shown or has no output. A
    // client must not draw before its first configure, and some block until it arrives. A configure already
    // scheduled is reused, not sent twice.
    wlr_xdg_surface_schedule_configure(m_popup->base);
  }

  void Popup::handleMap() {
    // The map signal and the commit that maps the surface are not ordered relative to each other, so the blur is
    // derived here as well as on commit.
    updateBlur();
    syncBackdrop();
    // Only a grabbing popup owns the keyboard. A toplevel's popup reaches it through its already focused window.
    if (m_popup->seat == nullptr) {
      return;
    }
    if (LayerSurface* layer = LayerSurface::fromSurface(m_popup->parent)) {
      layer->focusForPopupGrab();
    }
  }

  void Popup::beginCloseAnimation() {
    // A layer that unmaps fades its whole popup tree itself, so only a popup leaving a mapped layer animates here.
    LayerSurface* layer = LayerSurface::fromSurface(m_popup->parent);
    const auto& animation = config().animation;
    if (layer == nullptr || !layer->mapped() || !animation.enabled || !animation.layers.enabled) {
      return;
    }
    Output* out = layer->output();
    auto* tree = static_cast<wlr_scene_tree*>(m_popup->base->data);
    int x = 0;
    int y = 0;
    // A popup that is not on screen (its layer hidden, say) has nothing to fade.
    if (out == nullptr || tree == nullptr || !wlr_scene_node_coords(&tree->node, &x, &y)) {
      return;
    }

    // The output's popup tree outlives the layer, which may go away mid-fade.
    wlr_scene_tree* parent = out->layerPopupTree(layer->layerSurface()->current.layer);
    int parentX = 0;
    int parentY = 0;
    wlr_scene_node_coords(&parent->node, &parentX, &parentY);
    wlr_scene_tree* snap = wlr_scene_tree_create(parent);
    if (snap == nullptr) {
      return;
    }
    if (!umbrielfx_scene_node_share_capture_policy(&snap->node, &tree->node)) {
      wlr_scene_node_destroy(&snap->node);
      return;
    }
    wlr_scene_node_set_position(&snap->node, x - parentX, y - parentY);

    SnapshotCopy copy;
    copy.dest = snap;
    wlr_scene_node* child = nullptr;
    wl_list_for_each(child, &tree->children, link) {
      copyForSnapshot(copy, child, child->x, child->y);
    }
    if (copy.copied == 0) {
      wlr_scene_node_destroy(&snap->node);
      return;
    }
    for (const auto& [blur, mask] : copy.masks) {
      for (const auto& [source, buffer] : copy.buffers) {
        if (source == mask) {
          wlr_scene_blur_set_transparency_mask_source(blur, buffer);
          break;
        }
      }
    }

    wlr_scene_node_copy_animations_for_snapshot(&snap->node, &tree->node);
    const auto& layers = animation.layers;
    (void)m_server->animateCloseSnapshot(
        out, snap, snap, {}, {},
        Server::CloseSnapshotOverrides{
            .durationMs = layers.durationMs, .curve = layers.curve, .style = "fade", .event = AnimationEvent::Layers
        }
    );
    wlr_output_schedule_frame(out->wlr());
  }

  void Popup::handleDestroy() {
    if (View* view = View::fromSurface(m_popup->parent); view != nullptr && m_blur.node() != nullptr) {
      view->effects().detachNodes(nullptr, nullptr, &m_blur.node()->node);
    }
    wl_list_remove(&m_commit.link);
    wl_list_remove(&m_reposition.link);
    wl_list_remove(&m_configure.link);
    wl_list_remove(&m_map.link);
    wl_list_remove(&m_unmap.link);
    wl_list_remove(&m_destroy.link);
    m_commit.link.next = nullptr;
    m_reposition.link.next = nullptr;
    m_configure.link.next = nullptr;
    m_map.link.next = nullptr;
    m_unmap.link.next = nullptr;
    m_destroy.link.next = nullptr;
    delete this;
  }

} // namespace umbriel
