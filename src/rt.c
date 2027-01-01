/* rt.c - the picture, on the graphics card, by ray tracing (Vulkan ray queries).
 *
 * This side decides what is there: it keeps the ground as patches of triangles, as fine as the screen can show and
 * coarser out of sight; every kind of object and every few streets of buildings as triangles of their own; and each
 * frame says where all of it is from the eye. What it looks like is worked out in world.comp.
 *
 * With no such card, or no Vulkan, rt_start says so and render.c draws everything instead.
 */
#include "pw.h"
int rt_on; char rt_name[256], rt_note[200]; double rt_ms, rt_cpu_ms, rt_scale = 1; int *over_lo, *over_hi;
#ifndef PW_VULKAN
int rt_start(void *x, uint32_t win, int must) { (void)x; (void)win; if (must) con_print("this pathwire was built without Vulkan"); return 0; }
int rt_frame(int w, int h, int less, double ms, int show) { (void)w; (void)h; (void)less; (void)ms; (void)show; return 0; }
int rt_lost(void) { return 0; }
int rt_ready(int wait) { (void)wait; return -1; }
double rt_less_cost(int from, int to) { (void)from; (void)to; return 1; }
int rt_still(int w, int h, int show) { (void)w; (void)h; (void)show; return 0; }
void rt_again(int w, int h) { (void)w; (void)h; }
void rt_read(uint32_t *o, int s) { (void)o; (void)s; }
int rt_sea(void) { return 0; }
int rt_holes(void) { return 0; }
int rt_pick(double x, double y, int w, int h, Pick *p) { (void)x; (void)y; (void)w; (void)h; (void)p; return 0; }
void rt_ground_changed(void) { }
uint32_t *rt_over(int w, int h) { (void)w; (void)h; return 0; }
void rt_stop(void) { }
#else
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <vulkan/vulkan.h>
#ifndef PW_DRM                                                               /* pathwire_drm is built from this file too, with no window and no xcb */
#include <xcb/xcb.h>
#include <vulkan/vulkan_xcb.h>
#endif
#include "font.h"
#include "world_spv.h"

#define COUNT(a) (int)(sizeof(a) / sizeof *(a))
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }

/* ------------------------------------------------------------------ the card */
static VkInstance inst; static VkPhysicalDevice pd; static VkDevice dev; static VkQueue queue; static uint32_t qf; static VkPhysicalDeviceMemoryProperties mp; static VkDeviceSize scr_align; static float ns_tick;
static VkCommandPool pool; static VkQueryPool times;
#define NF 2                                                                 /* frames on their way at once */
typedef struct { VkBuffer b; VkDeviceMemory m; VkDeviceSize size; uint64_t addr; char *p; } Buf;
static struct { VkCommandBuffer cb; VkFence fence; VkSemaphore got; Buf stage, uni, ins, holes; VkDeviceSize at; int busy, timed; VkDescriptorSet set; } fr[NF]; static int fi; static VkCommandBuffer cb; static int recording;
static PFN_vkGetAccelerationStructureBuildSizesKHR p_sizes; static PFN_vkCreateAccelerationStructureKHR p_create; static PFN_vkDestroyAccelerationStructureKHR p_destroy; static PFN_vkCmdBuildAccelerationStructuresKHR p_build; static PFN_vkGetAccelerationStructureDeviceAddressKHR p_addr;
static int pretend;                                                          /* it is the processor playing a graphics card, for trying things out */
static int lost;                                                             /* the card has stopped answering */
static int ok_(VkResult r, const char *what) { if (r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR) return 1; if (!lost) fprintf(stderr, "pathwire: Vulkan: %s: %d\n", what, (int)r); if (r == VK_ERROR_DEVICE_LOST || r == VK_ERROR_OUT_OF_DEVICE_MEMORY) lost = 1; return 0; }
#define OK(x) ok_(x, #x)

static int mem_type(uint32_t bits, VkMemoryPropertyFlags want)
{
  uint32_t i; for (i = 0; i < mp.memoryTypeCount; i++) if (bits >> i & 1 && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
  return -1;
}
enum { ON_CARD, FROM_HERE, TO_HERE };
static int buf_new(Buf *b, VkDeviceSize n, int where)
{
  VkBufferCreateInfo bi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = n, .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | (where == ON_CARD ? VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR : 0) };
  VkMemoryAllocateFlagsInfo fl = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO, .flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT }; VkMemoryRequirements r; VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = &fl }; const VkMemoryPropertyFlags H = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT; int t;
  memset(b, 0, sizeof *b); b->size = n; if (!OK(vkCreateBuffer(dev, &bi, NULL, &b->b))) return 0;
  vkGetBufferMemoryRequirements(dev, b->b, &r); t = where == ON_CARD ? mem_type(r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) : where == TO_HERE ? mem_type(r.memoryTypeBits, H | VK_MEMORY_PROPERTY_HOST_CACHED_BIT) : -1; if (t < 0) t = mem_type(r.memoryTypeBits, H); if (t < 0) return 0;
  ai.allocationSize = r.size; ai.memoryTypeIndex = t; if (!OK(vkAllocateMemory(dev, &ai, NULL, &b->m)) || !OK(vkBindBufferMemory(dev, b->b, b->m, 0))) return 0;
  if (where != ON_CARD && !OK(vkMapMemory(dev, b->m, 0, VK_WHOLE_SIZE, 0, (void **)&b->p))) return 0;
  { VkBufferDeviceAddressInfo a = { .sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, .buffer = b->b }; b->addr = vkGetBufferDeviceAddress(dev, &a); }
  return 1;
}
static void buf_free(Buf *b) { if (b->b) vkDestroyBuffer(dev, b->b, NULL); if (b->m) vkFreeMemory(dev, b->m, NULL); memset(b, 0, sizeof *b); }

static void wall_(void)                                                      /* everything before is done and seen by everything after */
{
  VkMemoryBarrier b = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT };
  vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &b, 0, NULL, 0, NULL);
}
static void wait_frame(int i) { if (fr[i].busy) { { VkResult r; int k = 0; while ((r = vkWaitForFences(dev, 1, &fr[i].fence, VK_TRUE, 5000000000ull)) == VK_TIMEOUT && k++ < 24) ; ok_(r, "waiting for a frame"); } fr[i].busy = 0; } }
static void begin(void)
{
  VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
  if (recording) return;
  wait_frame(fi); cb = fr[fi].cb; fr[fi].at = 0; vkResetCommandBuffer(cb, 0); OK(vkBeginCommandBuffer(cb, &bi)); recording = 1;
}
static void submit(VkSemaphore wait, VkSemaphore done)
{
  VkPipelineStageFlags at = VK_PIPELINE_STAGE_TRANSFER_BIT; VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .waitSemaphoreCount = !!wait, .pWaitSemaphores = &wait, .pWaitDstStageMask = &at, .commandBufferCount = 1, .pCommandBuffers = &cb, .signalSemaphoreCount = !!done, .pSignalSemaphores = &done };
  OK(vkEndCommandBuffer(cb)); vkResetFences(dev, 1, &fr[fi].fence); recording = 0; fr[fi].busy = OK(vkQueueSubmit(queue, 1, &si, fr[fi].fence));
}
static int waits, grew;                                                      /* in this frame: how often it had to wait for the card, and pieces of memory it asked for */
static void flush(void) { if (recording) { waits++; submit(VK_NULL_HANDLE, VK_NULL_HANDLE); wait_frame(fi); begin(); } }

/* room on the card, handed out in pieces from big buffers */
typedef struct { int chunk; VkDeviceSize off, size; } Mem;                   /* chunk is one more than its number, so 0 is none */
typedef struct { VkDeviceSize off, size; } Span;
static struct { Buf b; Span *hole; int n, cap; } chunk[64]; static int nchunk; static VkDeviceSize card_used;
#define CHUNK ((VkDeviceSize)64 << 20)
static int mem_new(Mem *m, VkDeviceSize n)
{
  int c, i; n = (n + 255) & ~(VkDeviceSize)255; memset(m, 0, sizeof *m);
  for (c = 0; c < nchunk; c++) for (i = 0; i < chunk[c].n; i++) if (chunk[c].hole[i].size >= n) {
    Span *h = &chunk[c].hole[i]; m->chunk = c + 1; m->off = h->off; m->size = n; h->off += n; h->size -= n; if (!h->size) { chunk[c].n--; memmove(h, h + 1, (chunk[c].n - i) * sizeof *h); } card_used += n; return 1;
  }
  if (nchunk == COUNT(chunk) || !buf_new(&chunk[nchunk].b, n > CHUNK ? n : CHUNK, ON_CARD)) return 0;
  grew++; c = nchunk++; chunk[c].cap = 64; chunk[c].hole = malloc(64 * sizeof(Span)); chunk[c].n = 1; chunk[c].hole[0].off = 0; chunk[c].hole[0].size = chunk[c].b.size; return mem_new(m, n);
}
static void mem_give(Mem *m)
{
  int c = m->chunk - 1, i, n; Span *h; if (c < 0) return;
  card_used -= m->size; if (chunk[c].n + 1 > chunk[c].cap) chunk[c].hole = realloc(chunk[c].hole, (chunk[c].cap *= 2) * sizeof(Span));
  h = chunk[c].hole; n = chunk[c].n; for (i = 0; i < n && h[i].off < m->off; i++) ;
  if (i && h[i - 1].off + h[i - 1].size == m->off) { h[i - 1].size += m->size; if (i < n && h[i - 1].off + h[i - 1].size == h[i].off) { h[i - 1].size += h[i].size; memmove(h + i, h + i + 1, (n - i - 1) * sizeof *h); chunk[c].n--; } }
  else if (i < n && m->off + m->size == h[i].off) { h[i].off = m->off; h[i].size += m->size; }
  else { memmove(h + i + 1, h + i, (n - i) * sizeof *h); h[i].off = m->off; h[i].size = m->size; chunk[c].n++; }
  memset(m, 0, sizeof *m);
}
#define MEM_BUF(m) (chunk[(m).chunk - 1].b.b)
#define MEM_AT(m) (chunk[(m).chunk - 1].b.addr + (m).off)

/* things to throw away once no frame is using them */
static struct { Mem m; VkAccelerationStructureKHR as; long when; } *junk; static int njunk, cjunk; static long tick;
static void later(Mem *m, VkAccelerationStructureKHR *as) { if (!m->chunk && !(as && *as)) return; if (njunk == cjunk) junk = realloc(junk, (cjunk = cjunk ? 2 * cjunk : 256) * sizeof *junk); junk[njunk].m = *m; junk[njunk].as = as ? *as : VK_NULL_HANDLE; junk[njunk++].when = tick; memset(m, 0, sizeof *m); if (as) *as = VK_NULL_HANDLE; }
static VkAccelerationStructureKHR *alive; static int nalive, calive;             /* every one there is, so that none is left at the end */
static void tree_free(VkAccelerationStructureKHR a) { int i; for (i = nalive - 1; i >= 0; i--) if (alive[i] == a) { alive[i] = alive[--nalive]; break; } p_destroy(dev, a, NULL); }
static void sweep(void) { int i, n = 0; for (i = 0; i < njunk; i++) { if (tick - junk[i].when > NF) { if (junk[i].as) tree_free(junk[i].as); mem_give(&junk[i].m); } else junk[n++] = junk[i]; } njunk = n; }

#define STAGE ((VkDeviceSize)48 << 20)
static char *stage(VkDeviceSize n, VkDeviceSize *off) { if (((fr[fi].at + 15) & ~(VkDeviceSize)15) + n > STAGE) flush(); *off = (fr[fi].at + 15) & ~(VkDeviceSize)15; fr[fi].at = *off + n; return fr[fi].stage.p + *off; }
static void send(VkBuffer to, VkDeviceSize at, const void *data, VkDeviceSize n)
{
  const char *s = data; VkDeviceSize k;
  for (; n; n -= k, s += k, at += k) { VkBufferCopy c; k = n < STAGE / 2 ? n : STAGE / 2; memcpy(stage(k, &c.srcOffset), s, k); c.dstOffset = at; c.size = k; vkCmdCopyBuffer(cb, fr[fi].stage.b, to, 1, &c); }
}
static int put(Mem *m, const void *data, VkDeviceSize n) { later(m, NULL); if (!mem_new(m, n ? n : 16)) return 0; if (n) send(MEM_BUF(*m), m->off, data, (n + 3) & ~(VkDeviceSize)3); return 1; }

/* ------------------------------------------------------------------ triangles the rays can find */
typedef struct { VkAccelerationStructureGeometryKHR g; VkAccelerationStructureBuildGeometryInfoKHR b; VkAccelerationStructureBuildRangeInfoKHR r; } Job;
#define NJOB 64
static Job jobs[NJOB]; static int njob; static Buf scratch; static VkDeviceSize scr_at;
static void build_now(void)
{
  static VkAccelerationStructureBuildGeometryInfoKHR b[NJOB]; static const VkAccelerationStructureBuildRangeInfoKHR *r[NJOB]; int i; if (!njob) return;
  for (i = 0; i < njob; i++) { b[i] = jobs[i].b; b[i].pGeometries = &jobs[i].g; r[i] = &jobs[i].r; }
  wall_(); p_build(cb, njob, b, r); wall_(); njob = 0; scr_at = 0;
}
static void tri_geo(Job *j, uint64_t v, int nv, uint64_t ix, int ntri)
{
  memset(j, 0, sizeof *j); j->g = (VkAccelerationStructureGeometryKHR){ .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR, .geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR, .flags = VK_GEOMETRY_OPAQUE_BIT_KHR };
  j->g.geometry.triangles = (VkAccelerationStructureGeometryTrianglesDataKHR){ .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR, .vertexFormat = VK_FORMAT_R32G32B32_SFLOAT, .vertexData.deviceAddress = v, .vertexStride = 12, .maxVertex = nv - 1, .indexType = ix ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_NONE_KHR, .indexData.deviceAddress = ix };
  j->b = (VkAccelerationStructureBuildGeometryInfoKHR){ .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR, .type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, .flags = pretend ? VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR : VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR, .mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR, .geometryCount = 1, .pGeometries = &j->g }; j->r.primitiveCount = ntri;
}
static VkAccelerationStructureBuildSizesInfoKHR geo_size(const Job *j) { VkAccelerationStructureBuildSizesInfoKHR s = { .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR }; VkAccelerationStructureBuildGeometryInfoKHR b = j->b; b.pGeometries = &j->g; p_sizes(dev, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &b, &j->r.primitiveCount, &s); return s; }
static uint64_t tree_new(Job *j, const VkAccelerationStructureBuildSizesInfoKHR *s, VkBuffer b, VkDeviceSize off, VkAccelerationStructureKHR *as)       /* queues the building of it; it goes at b + off, which must be a multiple of 256 */
{
  VkAccelerationStructureCreateInfoKHR ci = { .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR, .buffer = b, .offset = off, .size = s->accelerationStructureSize, .type = j->b.type }; VkAccelerationStructureDeviceAddressInfoKHR ai = { .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR }; VkDeviceSize need = (s->buildScratchSize + scr_align - 1) & ~(scr_align - 1);
  if (!OK(p_create(dev, &ci, NULL, as))) return 0;
  if (nalive == calive) alive = realloc(alive, (calive = calive ? 2 * calive : 1024) * sizeof *alive);
  alive[nalive++] = *as;
  if (njob == NJOB || scr_at + need + scr_align > scratch.size) build_now();
  if (need + scr_align > scratch.size) { flush(); buf_free(&scratch); if (!buf_new(&scratch, need + scr_align, ON_CARD)) return 0; }
  j->b.dstAccelerationStructure = *as; j->b.scratchData.deviceAddress = ((scratch.addr + scr_align - 1) & ~(scr_align - 1)) + scr_at; scr_at += need; jobs[njob++] = *j;
  ai.accelerationStructure = *as; return p_addr(dev, &ai);
}

/* ------------------------------------------------------------------ the layouts world.comp reads: keep them the same */
typedef struct { double lat1, lon0, per; float scale; int w, h, nmip, wrap, pad; uint64_t mip[16]; int mw[16], mh[16]; } GLayer;
typedef struct { double lat0, lon0, dla, dlo; float up[4][3], mx, my, wet, skirt; int hl[4], cl[4], wl[4], sl[4]; uint64_t seg, cell, verts; int nseg, roof; } GPatch;
typedef struct { int kind, mat, rule, axis; float p[3], s[3], t[2], bx[3], by[3], bz[3], color[3], ink[3]; int main_, cols, rows, text; float w, narrow; } GPart;
typedef struct { uint64_t verts, tris; float sc[3], color[3]; int part0, hascolor; float alt, seed; } GEnt;
typedef struct { uint64_t verts, tris; } GCell;
typedef struct { float at[3], e[3], n[3], u[3], h, r, base, s, s2; } GBlock;
typedef struct { float at[3], e[3], n[3], u[3], a[2], b[2], s0, left, right, alt, x, y, lit; int kind, cls, lanes, ramp, of; } GSlab;
typedef struct {
  uint64_t layers, patches, parts, ents, cells, blocks, text, font, blue, over, trees, slabs, spans; double grid_lat, grid_lon, grid_ky, grid_kx;
  float r[3], u[3], f[3], pr[3], pu[3], pf[3], deye[3], k[4], pk[4], jit[2]; int size[2], psize[2], out[2];
  float sun[3], sunu[3], sunv[3], up[3], eyen[3], eyealt, near, air, relief, bright, shadow, roads, grid, wire, still, expo, moon, cone, sea; uint32_t frame, n; int mesh; float town[4], swell, pad_;
} GFrame;
_Static_assert(sizeof(GPatch) == 192 && sizeof(GPart) == 132 && sizeof(GEnt) == 56 && sizeof(GBlock) == 68 && sizeof(GSlab) == 112, "as in world.comp");
static void f3(float *o, V3 v) { o[0] = v.x; o[1] = v.y; o[2] = v.z; }
static void lin3(float *o, uint32_t c) { int i; for (i = 0; i < 3; i++) o[i] = pow((c >> (16 - 8 * i) & 255) / 255., 2.2); }
static float hash2(int64_t x, int64_t y) { uint64_t h = (uint64_t)x * 0x9E3779B97F4A7C15ull ^ (uint64_t)y * 0xC2B2AE3D27D4EB4Full; h ^= h >> 29; h *= 0xBF58476D1CE4E5B9ull; h ^= h >> 32; return (h & 0xffffff) * (1.f / 16777216); }

static Mem m_layers, m_grid, m_font, m_blue, m_patches, m_index, m_parts, m_ents, m_text, m_cells, m_blocks, m_slabs, m_spans;

static int send_layers(void)
{
  GLayer *g = calloc(nlayers ? nlayers : 1, sizeof *g); VkDeviceSize n = 0; int i, m, ok;
  for (i = 0; i < nlayers; i++) for (m = 0; m < layers[i].nmip; m++) n += ((size_t)layers[i].mw[m] * layers[i].mh[m] * (layers[i].kind == 'h' || layers[i].kind == 's' ? 2 : 1) + 15) & ~15;
  if (!mem_new(&m_grid, n + 16)) { free(g); return 0; }
  for (n = 0, i = 0; i < nlayers; i++) {
    const Layer *l = &layers[i]; g[i].lat1 = l->lat1; g[i].lon0 = l->lon0; g[i].per = l->per; g[i].scale = l->scale; g[i].w = l->w; g[i].h = l->h; g[i].nmip = l->nmip; g[i].wrap = l->per * 360 <= l->w + .5;
    for (m = 0; m < l->nmip; m++) { size_t k = (size_t)l->mw[m] * l->mh[m] * (l->kind == 'h' || l->kind == 's' ? 2 : 1); g[i].mw[m] = l->mw[m]; g[i].mh[m] = l->mh[m]; g[i].mip[m] = MEM_AT(m_grid) + n; send(MEM_BUF(m_grid), m_grid.off + n, l->mip[m], k & ~(size_t)3);
      if (k & 3) { char t[4] = { 0 }; memcpy(t, (char *)l->mip[m] + (k & ~(size_t)3), k & 3); send(MEM_BUF(m_grid), m_grid.off + n + (k & ~(size_t)3), t, 4); } n += (k + 15) & ~15; }
  }
  ok = put(&m_layers, g, nlayers * sizeof *g); free(g); return ok;
}

/* 64 x 64 numbers, each far from the ones like it: grain spread like this is the easiest to smooth away (void and cluster) */
static int send_blue(void)
{
  enum { S = 64, A = S * S }; static float e[A], k[A]; static unsigned char on[A]; static uint16_t rank[A]; int i, j, n, x, y, ones = A / 10; uint32_t r = 12345;
#define ADD(at_, w) do { int x0 = (at_) % S, y0 = (at_) / S, a_, b_; for (b_ = 0; b_ < S; b_++) for (a_ = 0; a_ < S; a_++) e[b_ * S + a_] += (w) * k[((b_ - y0) & (S - 1)) * S + ((a_ - x0) & (S - 1))]; } while (0)
  for (y = 0; y < S; y++) for (x = 0; x < S; x++) { int a = x < S / 2 ? x : S - x, b = y < S / 2 ? y : S - y; k[y * S + x] = exp(-(a * a + b * b) / (2 * 1.9 * 1.9)); }
  for (i = 0; i < ones; ) { r = r * 1664525 + 1013904223; j = r >> 20; if (!on[j]) { on[j] = 1; ADD(j, 1); i++; } }
  for (n = 0; n < 2000; n++) { int c = -1, v = -1; for (i = 0; i < A; i++) if (on[i] && (c < 0 || e[i] > e[c])) c = i; on[c] = 0; ADD(c, -1); for (i = 0; i < A; i++) if (!on[i] && (v < 0 || e[i] < e[v])) v = i; on[v] = 1; ADD(v, 1); if (v == c) break; }
  { static unsigned char on0[A]; static float e0[A]; memcpy(on0, on, sizeof on); memcpy(e0, e, sizeof e);
    for (n = ones - 1; n >= 0; n--) { int c = -1; for (i = 0; i < A; i++) if (on[i] && (c < 0 || e[i] > e[c])) c = i; on[c] = 0; ADD(c, -1); rank[c] = n; }
    memcpy(on, on0, sizeof on); memcpy(e, e0, sizeof e); }
  for (n = ones; n < A; n++) { int v = -1; for (i = 0; i < A; i++) if (!on[i] && (v < 0 || e[i] < e[v])) v = i; on[v] = 1; ADD(v, 1); rank[v] = n; }
  for (i = 0; i < A; i++) rank[i] = rank[i] * 16;
  return put(&m_blue, rank, sizeof rank);
}

/* ------------------------------------------------------------------ the ground */
#define M 32
#define NV ((M + 1) * (M + 1) + 4 * M)
#define NTRI (2 * M * M + 8 * M)
#define MAXSLOT 8192
#define TREELEV 15                                                           /* from this fine on (150 m across) each tree is one of its own */
typedef struct { int lev, ix, iy, slot, built, used, want, sent; double lat0, lon0, dla, dlo, mx, my; V3 mid; float (*v)[3], rmax, skirt, ball[16][4]; int nseg; float *seg; int *cell; int16_t (*shove)[2]; Mem m; VkAccelerationStructureKHR as; uint64_t addr; GPatch g;   uint64_t open; } Patch;
#define NHASH 32768
static Patch *hash[NHASH]; static int npatch, slots[MAXSLOT], nslot, frame; static Patch *show[MAXSLOT], *todo[MAXSLOT], *want[MAXSLOT]; static int nshow, ntodo, nwant, pending; static VkAccelerationStructureBuildSizesInfoKHR patch_size;

static void pick_layers(int kind, double la0, double lo0, double la1, double lo1, int *o)       /* the grids that matter here, finest first */
{
  int k, n = 0; for (k = 0; k < 4; k++) o[k] = -1;
  for (k = nlayers - 1; k >= 0 && n < 4; k--) {
    const Layer *l = &layers[k]; double e = 12 / l->per, s = l->lat1 - l->h / l->per, r = l->lon0 + l->w / l->per; if (l->kind != kind) continue;
    if (l->per * 360 <= l->w + .5) { o[n++] = k; break; }
    if (la1 < s || la0 > l->lat1 || lo1 < l->lon0 || lo0 > r) continue;
    o[n++] = k; if (la0 > s + e && la1 < l->lat1 - e && lo0 > l->lon0 + e && lo1 < r - e) break;
  }
  if (n == 4) for (k = 0; k < nlayers; k++) if (layers[k].kind == kind) { o[3] = k; break; }      /* the whole earth is always under them */
}

/* places something has cleared for itself (clear=60m): no woods there, seen from far off either */
static struct { double la, lo, r; } *open_; static int nopen;
static uint64_t open_of(const Patch *p)                                      /* which of them touch this patch */
{
  uint64_t h = 1 + (VAR(V_TREES) != 0); int i, j; double my = m_per_lat(p->lat0), mx = m_per_lon(p->lat0 + p->dla / 2);
  for (i = 0; i < nopen; i++) { double r = open_[i].r + 1.42 * p->my / M, v[3] = { open_[i].la, open_[i].lo, open_[i].r }; if (r * my <= 0 || open_[i].la < p->lat0 - r / my || open_[i].la > p->lat0 + p->dla + r / my || open_[i].lo < p->lon0 - r / mx || open_[i].lo > p->lon0 + p->dlo + r / mx) continue;
    for (j = 0; j < 3; j++) { uint64_t u; memcpy(&u, &v[j], 8); h = (h ^ u ^ u >> 29) * 1099511628211ull; } }
  return h;
}
/* The edge of a wood is steep, and the points of the ground can be 40 m apart. So the points on both sides of an edge are moved
   toward each other, and what would be a slope is a wall of trees. Along the rim they only move along it, as next door does */
static double chance_(int64_t a, int64_t b, int c) { uint64_t h = (uint64_t)a * 0x9e3779b97f4a7c15ull ^ (uint64_t)b * 0xc2b2ae3d27d4eb4full ^ (uint64_t)c * 0x165667b19e3779f9ull; h = (h ^ h >> 29) * 0xbf58476d1ce4e5b9ull; return (h >> 40) / 16777216.; }
static void shove(Patch *p, double (*top)[M + 1])
{
  float low[M + 1][M + 1]; int i, j, k; memset(low, 0, sizeof low); p->shove = calloc((M + 1) * (M + 1), sizeof *p->shove);
  for (j = 0; j <= M; j++) for (i = 0; i <= M; i++) {
    static const int D[4][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } }; int in = top[j][i] > 0, d[2] = { 0, 0 }, rim[2] = { i == 0 || i == M, j == 0 || j == M }; double l;
    for (k = 0; k < 4; k++) { int x = i + D[k][0], y = j + D[k][1]; if (rim[k >> 1] || x < 0 || y < 0 || x > M || y > M || (top[y][x] > 0) == in) continue; d[k >> 1] += D[k][0] + D[k][1]; }
    if ((l = hypot(d[0], d[1])) > 0) {
      int64_t a = llround((p->lat0 + p->dla * j / M) * 1e6), b = llround((p->lon0 + p->dlo * i / M) * 1e6); double far = .22 + .22 * chance_(a, b, 21); if (in) low[j][i] = .62 + .3 * chance_(a, b, 22);      /* ragged, and lower at the edge */
      for (k = 0; k < 2; k++) p->shove[j * (M + 1) + i][k] = 65534 * far * d[k] / l;
    }
  }
  for (j = 0; j <= M; j++) for (i = 0; i <= M; i++) if (low[j][i]) top[j][i] *= low[j][i];
}
static void patch_build(Patch *p)
{
  int any = 0; double top[M + 1][M + 1]; int i, j, k; unsigned char clear[(M + 1) * (M + 1)]; double res = p->my / M, hlo = 1e9, hhi = -1e9, cl[M + 1], sl[M + 1], wn = 1, wm = 0; V3 up, d; GPatch *g = &p->g;
  p->nseg = g->nseg = ground_lines(p->lat0, p->lon0, p->dla, p->dlo, &p->seg, &p->cell); g->roof = VAR(V_TREES) && p->lev < TREELEV;
  if (g->roof) {
    clearings(p->seg, p->nseg, p->mx, p->my, M, clear); p->open = open_of(p);
    for (k = 0; k < nopen; k++) {
      double r = open_[k].r + 1.42 * fmax(p->my, p->mx) / M, y = (open_[k].la - p->lat0) / p->dla, x = (open_[k].lo - p->lon0) / p->dlo, a = r / p->my, b = r / p->mx; if (open_[k].r < .3 * res || y < -a || y > 1 + a || x < -b || x > 1 + b) continue;
      for (j = 0; j <= M; j++) for (i = 0; i <= M; i++) if (hypot((j / (double)M - y) * p->my, (i / (double)M - x) * p->mx) < r) clear[j * (M + 1) + i] = 1;
    }
  }
  memset(top, 0, sizeof top); p->v = malloc(NV * sizeof *p->v); for (i = 0; i <= M; i++) { double lo = (p->lon0 + p->dlo * i / M) * RAD; cl[i] = cos(lo); sl[i] = sin(lo); }
  if (g->roof && res < 160) {                                                /* the tops of the trees */
    for (j = 0; j <= M; j++) for (i = 0; i <= M; i++) if (!clear[j * (M + 1) + i] && (top[j][i] = canopy(p->lat0 + p->dla * j / M, p->lon0 + p->dlo * i / M, res)) > 0) any = 1;
    if (any) shove(p, top);
  }
  for (j = 0; j <= M; j++) {
    double la0 = p->lat0 + p->dla * j / M, s0 = sin(la0 * RAD), c0 = cos(la0 * RAD), n0 = WGS_A / sqrt(1 - WGS_E2 * s0 * s0);
    for (i = 0; i <= M; i++) {
      const int16_t *q_ = p->shove ? p->shove[j * (M + 1) + i] : NULL; double la = la0, lo = p->lon0 + p->dlo * i / M, s = s0, c = c0, n = n0, cx = cl[i], sx = sl[i], h; V3 q;
      if (q_ && (q_[0] || q_[1])) { lo += p->dlo / M * q_[0] / 65534; la += p->dla / M * q_[1] / 65534; s = sin(la * RAD); c = cos(la * RAD); n = WGS_A / sqrt(1 - WGS_E2 * s * s); cx = cos(lo * RAD); sx = sin(lo * RAD); }
      h = ground(la, lo, res) + top[j][i]; q = vsub(v3((n + h) * c * cx, (n + h) * c * sx, (n * (1 - WGS_E2) + h) * s), p->mid); f3(p->v[j * (M + 1) + i], q); hlo = fmin(hlo, h); hhi = fmax(hhi, h); p->rmax = fmax(p->rmax, vlen(q) * 1.0001);
    }
  }
  p->skirt = fmin((hhi - hlo) * .15 + p->my * .001, p->my * .2); if (g->roof) p->skirt = fmax(p->skirt, 28 * clampd((160 - res) / 80, 0, 1)); up = enu_at(p->lat0 + p->dla / 2, p->lon0 + p->dlo / 2).u; d = vmul(up, -p->skirt); p->rmax += p->skirt;
  for (i = 0; i < 4 * M; i++) { int e = i / M, x = i % M, at = e == 0 ? x : e == 1 ? x * (M + 1) + M : e == 2 ? M * (M + 1) + M - x : (M - x) * (M + 1); float *f = p->v[(M + 1) * (M + 1) + i]; const float *q = p->v[at]; f[0] = q[0] + d.x; f[1] = q[1] + d.y; f[2] = q[2] + d.z; }
  for (k = 0; k < 16; k++) {                                                 /* a ball round each sixteenth of it, for finding what is under the mouse */
    int x0 = (k & 3) * (M / 4), y0 = (k >> 2) * (M / 4), a = (y0 + M / 8) * (M + 1) + x0 + M / 8; float *b = p->ball[k], r = 0; memcpy(b, p->v[a], 12);
    for (j = y0; j <= y0 + M / 4; j++) for (i = x0; i <= x0 + M / 4; i++) { const float *q = p->v[j * (M + 1) + i]; r = fmaxf(r, hypotf(hypotf(q[0] - b[0], q[1] - b[1]), q[2] - b[2])); } b[3] = r * 1.001f;
  }
  for (j = 0; j <= M; j++) for (i = 0; i <= M; i++) { double w = water_at(p->lat0 + p->dla * j / M, p->lon0 + p->dlo * i / M, p->my / 240); wn = fmin(wn, w); wm = fmax(wm, w); }
  g->lat0 = p->lat0; g->lon0 = p->lon0; g->dla = p->dla; g->dlo = p->dlo; g->mx = p->mx; g->my = p->my; g->skirt = p->skirt; g->wet = wm <= .01 ? 0 : wn >= .995 ? 1 : 2;
  for (i = 0; i < 4; i++) f3(g->up[i], enu_at(p->lat0 + p->dla * (i >> 1), p->lon0 + p->dlo * (i & 1)).u);
  { double a = p->dla * .02, b = p->dlo * .02; pick_layers('h', p->lat0 - a, p->lon0 - b, p->lat0 + p->dla + a, p->lon0 + p->dlo + b, g->hl); pick_layers('c', p->lat0, p->lon0, p->lat0 + p->dla, p->lon0 + p->dlo, g->cl); pick_layers('w', p->lat0, p->lon0, p->lat0 + p->dla, p->lon0 + p->dlo, g->wl); pick_layers('s', p->lat0, p->lon0, p->lat0 + p->dla, p->lon0 + p->dlo, g->sl); }
  p->built = 1;
}
static void build_job(int k, int t) { (void)t; patch_build(todo[k]); }

static void patch_send(Patch *p)                                             /* to the card, once built */
{
  if (p->sent) return;
  VkDeviceSize nv = (NV * 12 + (p->shove ? (M + 1) * (M + 1) * 4 : 0) + 255) & ~255, na = (patch_size.accelerationStructureSize + 255) & ~(VkDeviceSize)255, ns = p->nseg * 48, nc = p->nseg ? (401 + p->cell[400]) * 4 : 0; Job j;
  if (!mem_new(&p->m, nv + na + ns + nc + 16)) return;
  send(MEM_BUF(p->m), p->m.off, p->v, NV * 12); p->g.verts = MEM_AT(p->m);
  if (p->shove) { send(MEM_BUF(p->m), p->m.off + NV * 12, p->shove, (M + 1) * (M + 1) * 4); p->g.roof = 2; free(p->shove); p->shove = NULL; }
  if (p->nseg) { VkDeviceSize a = p->m.off + nv + na; send(MEM_BUF(p->m), a, p->seg, ns); send(MEM_BUF(p->m), a + ns, p->cell, nc); p->g.seg = MEM_AT(p->m) + nv + na; p->g.cell = p->g.seg + ns; free(p->seg); free(p->cell); p->seg = NULL; p->cell = NULL; }
  send(MEM_BUF(m_patches), m_patches.off + (VkDeviceSize)p->slot * sizeof(GPatch), &p->g, sizeof p->g);
  tri_geo(&j, MEM_AT(p->m), NV, MEM_AT(m_index), NTRI); p->addr = tree_new(&j, &patch_size, MEM_BUF(p->m), p->m.off + nv, &p->as); p->sent = 1;
}
static void patch_free(Patch *p) { later(&p->m, &p->as); slots[nslot++] = p->slot; free(p->v); free(p->shove); free(p->seg); free(p->cell); free(p); }
static unsigned spot_of(int lev, int ix, int iy) { return (lev * 73856093u ^ ix * 19349663u ^ iy * 83492791u) % NHASH; }
static Patch *patch_get(int lev, int ix, int iy)
{
  unsigned h = spot_of(lev, ix, iy); Patch *p;
  for (; (p = hash[h]); h = (h + 1) % NHASH) if (p->lev == lev && p->ix == ix && p->iy == iy) { p->used = frame; return p; }
  if (!nslot) return NULL;
  p = calloc(1, sizeof *p); hash[h] = p; npatch++; p->slot = slots[--nslot]; p->lev = lev; p->ix = ix; p->iy = iy; p->used = frame;
  p->dla = p->dlo = 45. / ldexp(1, lev); p->lat0 = -90 + iy * p->dla; p->lon0 = -180 + ix * p->dlo; p->my = m_per_lat(p->lat0 + p->dla / 2) * p->dla; p->mx = m_per_lon(p->lat0 + p->dla / 2) * p->dlo;
  p->mid = ecef(p->lat0 + p->dla / 2, p->lon0 + p->dlo / 2, ground(p->lat0 + p->dla / 2, p->lon0 + p->dlo / 2, p->my / M)); return p;
}
static int trim_now; static void patch_trim(void)
{
  static Patch *keep[MAXSLOT]; int i, n = 0, age = npatch > 6000 ? 2 : npatch > 4000 ? 20 : 240; if (!trim_now && npatch < 1500 + 2 * nshow && npatch < 5000) return;
  trim_now = 0;
  for (i = 0; i < NHASH; i++) { if (hash[i]) { if (frame - hash[i]->used <= age) keep[n++] = hash[i]; else patch_free(hash[i]); } hash[i] = NULL; }
  npatch = n; for (i = 0; i < n; i++) { unsigned h = spot_of(keep[i]->lev, keep[i]->ix, keep[i]->iy); while (hash[h]) h = (h + 1) % NHASH; hash[h] = keep[i]; }
}
void rt_ground_changed(void) { int i; if (!rt_on) return; for (i = 0; i < NHASH; i++) if (hash[i]) { patch_free(hash[i]); hash[i] = NULL; } npatch = 0; }

static double side_l, side_v, tan_l, tan_v;
/* how many pixels across a patch would be, less for ground seen edge on; less again out of sight, where it only throws shadows and light */
static int in_sight(int lev, int ix, int iy, double *px, int *seen)
{
  double d = 45. / ldexp(1, lev), la = -90 + (iy + .5) * d, lo = -180 + (ix + .5) * d, my = 111320 * d, r, dist, R, D, up = fmax(view.eyealt - view.ground, 1e-5), x, y, z, q; V3 c, eu;
  c = vsub(ecef(la, lo, ground(la, lo, my / M)), view.eyed); r = my * .75 * (d > 20 ? 1.1 : 1); q = r + fmin(9000, my * .5);
  R = WGS_B - 500; D = vlen(view.eyed); eu = vadd(c, view.eyed);             /* over the horizon? */
  if (acos(clampd(vdot(eu, view.eyed) / (vlen(eu) * D), -1, 1)) > acos(clampd(R / D, 0, 1)) + .055 + r / R) return 0;
  x = vdot(c, view.r); y = vdot(c, view.u); z = vdot(c, view.f); *seen = z > -q && fabs(x) - z * tan_l < q * side_l && fabs(y) - z * tan_v < q * side_v;
  dist = fmax(vlen(c) - r, up * .9); *px = my * view.fy / dist * sqrt(clampd(up / dist, .15, 1)); if (!*seen) { if (view.eyealt > 2e5) return 0; *px *= .3; }
  if (lev < TREELEV && lev > 8 && VAR(V_TREES) && dist < (*seen ? 1 : .25) * clampd(view.fy, 600, 1500)) *px = 1e9;          /* near enough to see single trees */
  return 1;
}
static double most; static int build_all;
static void take(Patch *p) { if (nshow < MAXSLOT) show[nshow++] = p; }
/* a patch that is wanted but not made yet is never a hole: the coarser one it is part of stands in, or the finer ones it is
   made of. Only with neither to hand is it made on the spot */
static void descend(int lev, int ix, int iy, double px)
{
  Patch *p, *q; int k, miss = 0, any = 0, vis[4] = { 0 }, seen[4]; double kp[4];
#define KID(k) 2 * ix + (k & 1), 2 * iy + (k >> 1)
  if (lev < 1 || (lev < 33 && px > most)) {
    for (k = 0; k < 4; k++) vis[k] = in_sight(lev + 1, KID(k), &kp[k], &seen[k]);
    if (!build_all && lev >= 1 && (p = patch_get(lev, ix, iy)) && p->built) {
      for (k = 0; k < 4; k++) if (vis[k] && (!(q = patch_get(lev + 1, KID(k))) || !q->built)) { miss = 1; if (q && q->want != frame && nwant < MAXSLOT) { q->want = frame; q->lev = lev + 1; want[nwant++] = q; } }
      if (miss) { take(p); return; }
    }
    for (k = 0; k < 4; k++) if (vis[k]) descend(lev + 1, KID(k), kp[k]);
    return;
  }
  if (!(p = patch_get(lev, ix, iy))) return;
  if (!p->built && !build_all) {
    for (k = 0; k < 4; k++) if ((vis[k] = in_sight(lev + 1, KID(k), &kp[k], &seen[k]))) { any = 1; if (!(q = patch_get(lev + 1, KID(k))) || !q->built) miss = 1; }
    if (any && !miss) { if (p->want != frame && nwant < MAXSLOT) { p->want = frame; want[nwant++] = p; } for (k = 0; k < 4; k++) if (vis[k]) take(patch_get(lev + 1, KID(k))); return; }
  }
  if (!p->built && ntodo < MAXSLOT) todo[ntodo++] = p;
  take(p);
}
static int coarser(const void *a, const void *b) { const Patch *p = *(Patch *const *)a, *q = *(Patch *const *)b; return p->lev != q->lev ? p->lev - q->lev : p->ix != q->ix ? p->ix - q->ix : p->iy - q->iy; }

static void find_open(void)                                                  /* when what is cleared has changed, the woods it touches are made again */
{
  static int was = -1, trees = -1; int i, n = 0; if (was == ents_version && trees == (VAR(V_TREES) != 0)) return;
  was = ents_version; trees = VAR(V_TREES) != 0; for (i = 0; i < nents; i++) n += ents[i].clear > 0 && !ents[i].hide;
  open_ = realloc(open_, (n + 1) * sizeof *open_); for (nopen = i = 0; i < nents; i++) if (ents[i].clear > 0 && !ents[i].hide) { open_[nopen].la = mpf_get_d(ents[i].geo.lat); open_[nopen].lo = mpf_get_d(ents[i].geo.lon); open_[nopen++].r = ents[i].clear; }
  for (i = 0; i < NHASH; i++) { Patch *p = hash[i]; if (p && p->built && p->lev < TREELEV && p->my / M < 160 && (p->g.roof || trees) && p->open != open_of(p)) { p->used = frame - 100000; trim_now = 1; } }
}
static void find_ground(double ms)                                           /* ms: how long may go on new ground, below 0 as long as it takes */
{
  int i, k; double t;
  frame++; build_all = ms < 0; find_open(); patch_trim(); nshow = ntodo = nwant = 0; most = 300 * sqrt(fmax(view.h, 360) / 720.); tan_l = view.w / 2. / view.fx * 1.12; tan_v = view.h / 2. / view.fy * 1.12; side_l = hypot(1, tan_l); side_v = hypot(1, tan_v);
  for (i = 0; i < 8; i++) for (k = 0; k < 4; k++) descend(0, i, k, 1e9);
  t = now(); parallel(ntodo, build_job); pending = nwant;
  if (nwant) { qsort(want, nwant, sizeof *want, coarser); for (i = 0; i < nwant && (!i || now() - t < ms); i += ntodo) { ntodo = nwant - i < 24 ? nwant - i : 24; memcpy(todo, want + i, ntodo * sizeof *todo); parallel(ntodo, build_job); } }
  for (i = 0; i < nshow; i++) patch_send(show[i]);
  for (i = 0; i < nwant; i++) if (want[i]->built) patch_send(want[i]);
}

/* ------------------------------------------------------------------ objects */
typedef struct { uint64_t key; int ntri, part0, used; float (*v)[3], (*box[3])[2][3]; uint32_t *tri; Mem m; VkAccelerationStructureKHR as; uint64_t addr, verts, tris; } Mesh;
static void boxes(Mesh *s)                                                   /* round every 8 triangles, every 64 and every 512, for rt_pick */
{
  int l, i, j, k; for (l = 0; l < 3; l++) {
    int of = l ? (s->ntri + (1 << 3 * l) - 1) >> 3 * l : 3 * s->ntri, by = l ? 8 : 24, n = (of + by - 1) / by; float (*b)[2][3] = s->box[l] = malloc(n * sizeof *b + 1);
    for (i = 0; i < n; i++) {
      float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f }; int end = by * (i + 1) < of ? by * (i + 1) : of;
      for (j = by * i; j < end; j++) { const float *p = l ? s->box[l - 1][j][0] : s->v[j], *q = l ? s->box[l - 1][j][1] : p; for (k = 0; k < 3; k++) { lo[k] = p[k] < lo[k] ? p[k] : lo[k]; hi[k] = q[k] > hi[k] ? q[k] : hi[k]; } }
      memcpy(b[i][0], lo, sizeof lo); memcpy(b[i][1], hi, sizeof hi);
    }
  }
}
static int hit_box(const float b[2][3], const double *o, const double *inv, double most_)
{
  double t0 = 0, t1 = most_; int k; for (k = 0; k < 3; k++) { double e = 1e-6 * (fabsf(b[0][k]) + fabsf(b[1][k])) + 1e-9, p = (b[0][k] - e - o[k]) * inv[k], q = (b[1][k] + e - o[k]) * inv[k]; if (p > q) { double t = p; p = q; q = t; } if (p > t0) t0 = p; if (q < t1) t1 = q; }
  return t0 <= t1;
}
static Mesh **mesh; static int nmesh, cmesh; static int *ent_mesh; static int saw = -1, saw_defs = -1; static GPart *gpart; static int ngpart, cgpart; static char *gtext; static int ngtext, cgtext;
static float (*tv)[3]; static uint32_t *ti; static int tn, tc;

static void tri(const Part *p, V3 a, V3 b, V3 c, uint32_t info)
{
  V3 v[3] = { a, b, c }; int i; if (tn == tc) { tc = tc ? 2 * tc : 1024; tv = realloc(tv, tc * 36); ti = realloc(ti, tc * 4); }
  for (i = 0; i < 3; i++) f3(tv[3 * tn + i], vmad(vmad(vmad(v3(p->p[0], p->p[1], p->p[2]), p->bx, v[i].x), p->by, v[i].y), p->bz, v[i].z));
  ti[tn++] = info;
}
static void quad(const Part *p, V3 a, V3 b, V3 c, V3 d, uint32_t info) { tri(p, a, b, c, info); tri(p, a, c, d, info); }
/* how many flat pieces go round something round: off by a five thousandth of its radius, or for a small part of a large thing by what you would not see beside the whole */
static int sides(double r, double whole) { double e = fmax(r * .0002, whole * 1.5e-5), n = PI / acos(1 - fmin(e / fmax(r, 1e-12), .5)); return (int)clampd(ceil(n / 4) * 4, 12, 160); }
/* faces: 0 -x, 1 +x, 2 -y, 3 +y, 4 bottom, 5 top, 6 round */
static void part_mesh(const Part *p, const Ent *e, int k, double whole)
{
  double x = p->s[0] / 2, y = p->s[1] / 2, h = p->s[2]; int j; uint32_t I = k << 8;
  switch (p->kind) {
  case P_BOARD: { int c, r; const char *t; double w; board_fit(p, e, &w, &c, &r, &t); x = w / 2; } /* fall through */
  case P_BOX: case P_TAPER: {
    double tx = p->kind == P_TAPER ? p->t[0] / 2 : x, ty = p->kind == P_TAPER ? p->t[1] / 2 : y; V3 q[8];
    for (j = 0; j < 4; j++) { double sx = j == 1 || j == 2 ? 1 : -1, sy = j > 1 ? 1 : -1; q[j] = v3(sx * x, sy * y, 0); q[j + 4] = v3(sx * tx, sy * ty, h); }
    quad(p, q[0], q[1], q[5], q[4], I | 2); quad(p, q[1], q[2], q[6], q[5], I | 1); quad(p, q[2], q[3], q[7], q[6], I | 3); quad(p, q[3], q[0], q[4], q[7], I); quad(p, q[3], q[2], q[1], q[0], I | 4); if (tx > 0 && ty > 0) quad(p, q[4], q[5], q[6], q[7], I | 5);
    break; }
  case P_CYL: {
    double r0 = p->s[0], r1 = p->t[0], a = 0, b; int n = sides(fmax(r0, r1), whole);
    for (j = 1; j <= n; j++, a = b) {
      V3 a0, a1, b0, b1; b = 2 * PI * j / n; a0 = v3(r0 * cos(a), r0 * sin(a), 0); b0 = v3(r0 * cos(b), r0 * sin(b), 0); a1 = v3(r1 * cos(a), r1 * sin(a), h); b1 = v3(r1 * cos(b), r1 * sin(b), h);
      if (r1 <= 0) tri(p, a0, b0, a1, I | 6); else quad(p, a0, b0, b1, a1, I | 6);
      tri(p, v3(0, 0, 0), b0, a0, I | 4); if (r1 > 0) tri(p, v3(0, 0, h), a1, b1, I | 5);
    }
    break; }
  case P_BALL: {
    int m = sides(fmax(p->s[0], fmax(p->s[1], h)), whole), n, u, v; m = m > 96 ? 96 : m; n = m / 2;
    for (v = 0; v < n; v++) for (u = 0; u < m; u++) {
      V3 q[4]; for (j = 0; j < 4; j++) { double t = PI * (v + (j > 1)) / n - PI / 2, g = 2 * PI * (u + (j == 1 || j == 2)) / m; q[j] = v3(p->s[0] * cos(t) * cos(g), p->s[1] * cos(t) * sin(g), h * sin(t)); }
      if (v == 0) tri(p, q[0], q[2], q[3], I | 6); else if (v == n - 1) tri(p, q[0], q[1], q[2], I | 6); else quad(p, q[0], q[1], q[2], q[3], I | 6);
    }
    break; }
  case P_LOFT:
    for (j = 0; j < p->n; j++) { const double *a = p->poly + 2 * j, *c = p->poly + 2 * ((j + 1) % p->n), *g = p->top + 2 * ((j + 1) % p->n), *q = p->top + 2 * j; quad(p, v3(a[0], a[1], 0), v3(c[0], c[1], 0), v3(g[0], g[1], h), v3(q[0], q[1], h), I | 2); }
    for (j = 0; j < p->ntri; j++) { const double *a = p->poly + 2 * p->tri[3*j], *c = p->poly + 2 * p->tri[3*j+1], *g = p->poly + 2 * p->tri[3*j+2]; tri(p, v3(g[0], g[1], 0), v3(c[0], c[1], 0), v3(a[0], a[1], 0), I | 4); }
    for (j = 0; j < p->ntop; j++) { const double *a = p->top + 2 * p->ttri[3*j], *c = p->top + 2 * p->ttri[3*j+1], *g = p->top + 2 * p->ttri[3*j+2]; tri(p, v3(a[0], a[1], h), v3(c[0], c[1], h), v3(g[0], g[1], h), I | 5); }
    break;
  case P_PRISM:
    for (j = 0; j < p->n; j++) { const double *a = p->poly + 2 * j, *c = p->poly + 2 * ((j + 1) % p->n); quad(p, v3(a[0], a[1], 0), v3(c[0], c[1], 0), v3(c[0], c[1], h), v3(a[0], a[1], h), I | 2); }
    for (j = 0; j < p->ntri; j++) { const double *a = p->poly + 2 * p->tri[3*j], *c = p->poly + 2 * p->tri[3*j+1], *g = p->poly + 2 * p->tri[3*j+2]; tri(p, v3(a[0], a[1], h), v3(c[0], c[1], h), v3(g[0], g[1], h), I | 5); tri(p, v3(g[0], g[1], 0), v3(c[0], c[1], 0), v3(a[0], a[1], 0), I | 4); }
    break;
  }
}
static uint64_t mash(uint64_t h, const void *d, size_t n) { const unsigned char *p = d; while (n--) h = (h ^ *p++) * 1099511628211ull; return h; }
static uint64_t def_key(const Def *d, const Ent *e)                          /* the same number for the same shape */
{
  uint64_t h = 1469598103934665603ull; int k;
  for (k = 0; k < d->npart; k++) {
    const Part *p = &d->part[k]; h = mash(h, &p->kind, 3 * sizeof(int)); h = mash(h, &p->color, 8); h = mash(h, p->p, sizeof p->p); h = mash(h, p->s, sizeof p->s); h = mash(h, p->t, sizeof p->t); h = mash(h, &p->bx, 3 * sizeof(V3)); h = mash(h, &p->axis, 1);
    if (p->n) h = mash(h, p->poly, p->n * (p->top ? 4 : 2) * sizeof(double));
    if (p->kind == P_BOARD) { int c, r; double w; const char *t; board_fit(p, e, &w, &c, &r, &t); h = mash(h, t, strlen(t) + 1); h = mash(h, &w, sizeof w); }
  }
  return h;
}
static void part_record(const Def *d, const Part *p, const Ent *e)
{
  GPart *g; if (ngpart == cgpart) gpart = realloc(gpart, (cgpart = cgpart ? 2 * cgpart : 256) * sizeof *gpart); g = &gpart[ngpart++]; memset(g, 0, sizeof *g);
  g->kind = p->kind; g->mat = p->mat; g->rule = p->rule; g->axis = p->axis; g->p[0] = p->p[0]; g->p[1] = p->p[1]; g->p[2] = p->p[2]; g->s[0] = p->s[0]; g->s[1] = p->s[1]; g->s[2] = p->s[2]; g->t[0] = p->t[0]; g->t[1] = p->t[1];
  f3(g->bx, p->bx); f3(g->by, p->by); f3(g->bz, p->bz); lin3(g->color, p->color); lin3(g->ink, p->ink); g->main_ = p->color == d->main;
  if (p->kind == P_BOARD) { const char *t; double w; size_t n; board_fit(p, e, &w, &g->cols, &g->rows, &t); g->w = w; g->narrow = p->narrow ? p->narrow : 1; n = strlen(t) + 1; if (ngtext + (int)n > cgtext) gtext = realloc(gtext, cgtext = 2 * (ngtext + n) + 256); g->text = ngtext; memcpy(gtext + ngtext, t, n); ngtext += n; }
}
static void find_objects(void)
{
  int i, k, n; GEnt *g; if (saw == ents_version && saw_defs == ndefs) return;
  saw = ents_version; saw_defs = ndefs; ngpart = ngtext = 0; ent_mesh = realloc(ent_mesh, (nents + 1) * sizeof *ent_mesh); g = calloc(nents + 1, sizeof *g); for (k = 0; k < nmesh; k++) mesh[k]->used = 0;
  for (i = 0; i < nents; i++) {
    Ent *e = &ents[i]; const Def *d = &defs[e->def]; uint64_t key; Mesh *s; ent_mesh[i] = -1; if (!d->npart) continue;
    key = def_key(d, e); for (k = 0; k < nmesh && mesh[k]->key != key; k++) ;
    if (k == nmesh) { if (nmesh == cmesh) mesh = realloc(mesh, (cmesh = cmesh ? 2 * cmesh : 64) * sizeof *mesh); s = mesh[nmesh++] = calloc(1, sizeof *s); s->key = key; tn = 0; for (n = 0; n < d->npart; n++) part_mesh(&d->part[n], e, n, d->r); s->ntri = tn; s->v = malloc(tn * 36 + 1); s->tri = malloc(tn * 4 + 1); memcpy(s->v, tv, tn * 36); memcpy(s->tri, ti, tn * 4); }
    s = mesh[k]; if (!s->ntri) continue;
    ent_mesh[i] = k; if (!s->used) { s->used = 1; s->part0 = ngpart; for (n = 0; n < d->npart; n++) part_record(d, &d->part[n], e); }
    if (!s->m.chunk) {
      Job j; VkAccelerationStructureBuildSizesInfoKHR z; VkDeviceSize nv = (s->ntri * 36 + 255) & ~255; tri_geo(&j, 1, 3 * s->ntri, 0, s->ntri); z = geo_size(&j); if (!mem_new(&s->m, nv + z.accelerationStructureSize + 256 + s->ntri * 4)) { ent_mesh[i] = -1; continue; }
      send(MEM_BUF(s->m), s->m.off, s->v, s->ntri * 36); s->verts = MEM_AT(s->m); s->tris = s->verts + nv + ((z.accelerationStructureSize + 255) & ~(VkDeviceSize)255); send(MEM_BUF(s->m), s->m.off + (s->tris - s->verts), s->tri, s->ntri * 4); tri_geo(&j, s->verts, 3 * s->ntri, 0, s->ntri); s->addr = tree_new(&j, &z, MEM_BUF(s->m), s->m.off + nv, &s->as);
    }
    g[i].verts = s->verts; g[i].tris = s->tris; for (k = 0; k < 3; k++) g[i].sc[k] = e->sc[k]; lin3(g[i].color, e->color); g[i].hascolor = e->hascolor; g[i].part0 = s->part0; g[i].alt = mpf_get_d(e->geo.alt); g[i].seed = e->yaw;
  }
  for (k = n = 0; k < nmesh; k++) { if (mesh[k]->used) { for (i = 0; k != n && i < nents; i++) if (ent_mesh[i] == k) ent_mesh[i] = n; mesh[n++] = mesh[k]; } else { later(&mesh[k]->m, &mesh[k]->as); free(mesh[k]->v); free(mesh[k]->tri); for (i = 0; i < 3; i++) free(mesh[k]->box[i]); free(mesh[k]); } } nmesh = n;
  put(&m_parts, gpart, ngpart * sizeof *gpart); put(&m_ents, g, nents * sizeof *g); put(&m_text, gtext, ngtext); free(g);
}

/* ------------------------------------------------------------------ trees: a few kinds, stood all over */
typedef struct { int ix, iy, used, n, seen, live; V3 mid; float (*m)[13]; Tree *t; } Wood;    /* m: 3 x 4 for each, from the middle; then what it is */
#define NWOOD 4096
#define NEAR_TREE 110.                                                        /* metres: nearer than this a tree has every leaf */
static Wood *wood[NWOOD]; static Wood *woods[MAXSLOT], *grow[MAXSLOT]; static int nwoods, ngrow, nwood; static Mesh kinds[15]; static Mem m_kinds; static int wood_ents;
static int touches(const Ent *e, V3 p, const Tree *t)                        /* trees=close: they may stand anywhere in its circle but on it. p: from its place to the tree's foot */
{
  double x = vdot(p, e->bx), y = vdot(p, e->by), z = vdot(p, e->bz); int k;
  for (k = 0; k < defs[e->def].npart; k++) {
    const Part *q = &defs[e->def].part[k]; double top = q->hi.z * e->sc[2] - z, m = top > 2.5 && q->lo.z * e->sc[2] - z < t->h ? t->r : .6, dx, dy;      /* leaves over a low wall are all right, a trunk in it is not */
    if (top < -.3 || q->rad > 1e14) continue;
    dx = fmax(q->lo.x * e->sc[0] - x, x - q->hi.x * e->sc[0]); dy = fmax(q->lo.y * e->sc[1] - y, y - q->hi.y * e->sc[1]); if (dx < m && dy < m) return 1;
  }
  return 0;
}
static void grow_job(int k, int th)
{
  Wood *w = grow[k]; double d = 45. / ldexp(1, TREELEV), la = -90 + w->iy * d, lo = -180 + w->ix * d; int i, j; (void)th;
  if (!w->used) w->n = trees_in(la, lo, d, d, &w->t), w->m = malloc((w->n + 1) * sizeof *w->m), w->mid = ecef(la + d / 2, lo + d / 2, 0);
  for (w->live = i = 0; i < w->n; i++) {                                     /* none where something has been put */
    const Tree *t = &w->t[i]; double h = ground(t->lat, t->lon, d * 111000 / M), c = cos(t->turn), s = sin(t->turn); V3 p = ecef(t->lat, t->lon, h); Enu f = enu_at(t->lat, t->lon); float *m = w->m[w->live]; V3 X, Y, o = vsub(p, w->mid);
    for (j = 0; j < nents; j++) { const Ent *e = &ents[j]; double r = fmax(e->clear, defs[e->def].npart ? e->r + t->r : 0); V3 q; if (r <= 0 || e->hide) continue; q = vsub(vadd(fix_d(&e->fix), e->mid), p); if (vdot(q, q) < r * r && !(e->close && vdot(q, q) >= e->clear * e->clear && !touches(e, vsub(p, fix_d(&e->fix)), t))) break; } if (j < nents) continue;
    X = vmul(vadd(vmul(f.e, c), vmul(f.n, s)), t->h); Y = vmul(vadd(vmul(f.e, -s), vmul(f.n, c)), t->h);
    m[0] = X.x; m[1] = Y.x; m[2] = f.u.x * t->h; m[3] = o.x; m[4] = X.y; m[5] = Y.y; m[6] = f.u.y * t->h; m[7] = o.y; m[8] = X.z; m[9] = Y.z; m[10] = f.u.z * t->h; m[11] = o.z; { uint32_t id = t->kind | (uint32_t)(hash2(lround(t->lat * 1e6), lround(t->lon * 1e6)) * 0xfffff) << 4; memcpy(&m[12], &id, 4); } w->live++;
  }
  w->used = 1;
}
static unsigned wood_at(int x, int y) { return (x * 73856093u ^ y * 19349663u) >> 5 & (NWOOD - 1); }
static void find_woods(void)
{
  int i, k, n, again = wood_ents != ents_version; Wood *w; nwoods = ngrow = 0; if (!VAR(V_TREES)) return;
  if (!kinds[0].ntri) {
    GCell g[15]; trees_start(); memset(g, 0, sizeof g); for (k = 0; k < 15; k++) { if (k == 7) continue; Mesh *s = &kinds[k]; float (*v)[3]; uint32_t *t; Job j; VkAccelerationStructureBuildSizesInfoKHR z; VkDeviceSize nv; s->ntri = n = tree_mesh(k, &v, &t); nv = (n * 36 + 255) & ~255; tri_geo(&j, 1, 3 * n, 0, n); z = geo_size(&j); if (!mem_new(&s->m, nv + z.accelerationStructureSize + 256 + n * 4)) return;
      g[k].verts = MEM_AT(s->m); g[k].tris = g[k].verts + nv + ((z.accelerationStructureSize + 255) & ~(VkDeviceSize)255); send(MEM_BUF(s->m), s->m.off, v, n * 36); send(MEM_BUF(s->m), s->m.off + (g[k].tris - g[k].verts), t, n * 4); tri_geo(&j, g[k].verts, 3 * n, 0, n); s->addr = tree_new(&j, &z, MEM_BUF(s->m), s->m.off + nv, &s->as); } put(&m_kinds, g, sizeof g); }
  if (nwood > NWOOD / 2) {                                                   /* those not seen for longest go. The others stay: to grow them all again in one frame is a hitch */
    static Wood *keep[NWOOD]; int age[2] = { 600, 2 }, m = 0; for (k = 0; k < 2; k++) { for (m = i = 0; i < NWOOD; i++) m += wood[i] && frame - wood[i]->seen <= age[k]; if (m < NWOOD / 3) break; }
    if (k == 2) k = 1;
    for (m = i = 0; i < NWOOD; i++) { if ((w = wood[i])) { if (frame - w->seen <= age[k]) keep[m++] = w; else { free(w->t); free(w->m); free(w); } } wood[i] = NULL; }
    for (nwood = m, i = 0; i < m; i++) { unsigned h = wood_at(keep[i]->ix, keep[i]->iy); while (wood[h]) h = (h + 1) & (NWOOD - 1); wood[h] = keep[i]; }
  }
  if (again) { wood_ents = ents_version; for (i = 0; i < NWOOD; i++) if (wood[i]) wood[i]->live = -1; }
  for (i = 0; i < nshow; i++) if (show[i]->lev >= TREELEV) {
    int s = show[i]->lev - TREELEV, x = show[i]->ix >> s, y = show[i]->iy >> s; unsigned h = wood_at(x, y); while ((w = wood[h]) && (w->ix != x || w->iy != y)) h = (h + 1) & (NWOOD - 1);
    if (!w) { w = wood[h] = calloc(1, sizeof *w); w->ix = x; w->iy = y; w->live = -1; nwood++; } if (w->seen == frame) continue; w->seen = frame; if (w->live < 0) grow[ngrow++] = w; if (nwoods < MAXSLOT) woods[nwoods++] = w;
  }
  parallel(ngrow, grow_job);
}

/* ------------------------------------------------------------------ buildings, a few streets to a tree */
typedef struct { V3 mid; double r; int n; Mem m; VkAccelerationStructureKHR as; uint64_t addr; GCell g; } Street;
static Street *street; static int nstreet; static uint64_t hidden = 1; static int *block_at; static const double CELL = .02;
static int by_place(const void *a, const void *b) { const Block *p = &blocks[*(const int *)a], *q = &blocks[*(const int *)b]; long x = lround(p->lat / CELL) * 100000 + lround(p->lon / CELL), y = lround(q->lat / CELL) * 100000 + lround(q->lon / CELL); return x < y ? -1 : x > y; }
static void find_buildings(void)
{
  uint64_t h = 1469598103934665603ull; int i, j, k, n, a, b, r; GBlock *gb; GCell *gc; float (*v)[3] = NULL; uint32_t *t = NULL; int cap = 0;
  if (!nblocks) return;
  for (i = 0; i < nblocks; i++) h = (h ^ (blocks[i].hide ? i + 1 : 0)) * 1099511628211ull;
  if (h == hidden) return;
  hidden = h; for (i = 0; i < nstreet; i++) later(&street[i].m, &street[i].as);
  if (!block_at) { block_at = malloc(nblocks * sizeof *block_at); for (i = 0; i < nblocks; i++) block_at[i] = i; qsort(block_at, nblocks, sizeof *block_at, by_place); street = calloc(nblocks, sizeof *street); }
  gb = calloc(nblocks, sizeof *gb); gc = calloc(nblocks, sizeof *gc);
  for (nstreet = 0, a = 0; a < nblocks; a = b) {
    Street *s = &street[nstreet]; for (b = a + 1; b < nblocks && !by_place(&block_at[a], &block_at[b]); b++) ;
    s->mid = blocks[block_at[a]].at; s->r = 0; n = 0;
    for (k = a; k < b; k++) {
      const Block *q = &blocks[block_at[k]]; V3 o = vsub(q->at, s->mid), T = vmul(q->f.u, q->h); GBlock *g = &gb[block_at[k]]; const float *p = q->pt; uint32_t id = block_at[k];
      f3(g->at, o); f3(g->e, q->f.e); f3(g->n, q->f.n); f3(g->u, q->f.u); g->h = q->h; g->r = q->r; g->base = q->base; g->s = hash2(id, 7); g->s2 = hash2(id, 11); if (q->hide) continue;
      s->r = fmax(s->r, vlen(o) + q->r + q->h); if (n + 2 * q->n + q->ntri > cap) { cap = 2 * (n + 2 * q->n + q->ntri); v = realloc(v, cap * 36); t = realloc(t, cap * 4); }
#define AT(i_) vadd(o, vadd(vmul(q->f.e, p[2 * (i_)]), vmul(q->f.n, p[2 * (i_) + 1])))
#define OUT(A_, B_, C_, info) (f3(v[3 * n], A_), f3(v[3 * n + 1], B_), f3(v[3 * n + 2], C_), t[n++] = (info))
      for (r = 0; r < q->nring; r++) for (j = q->ring[r]; j < q->ring[r + 1]; j++) { V3 x = AT(j), y = AT(j + 1 < q->ring[r + 1] ? j + 1 : q->ring[r]); OUT(x, y, vadd(y, T), id); OUT(x, vadd(y, T), vadd(x, T), id); }
      for (j = 0; j < q->ntri; j++) { V3 x = vadd(AT(q->tri[3*j]), T), y = vadd(AT(q->tri[3*j+1]), T), z = vadd(AT(q->tri[3*j+2]), T); OUT(x, y, z, id | 0x80000000u); }
    }
    if (n) {
      Job jb; VkAccelerationStructureBuildSizesInfoKHR z; VkDeviceSize nv = (n * 36 + 255) & ~255; tri_geo(&jb, 1, 3 * n, 0, n); z = geo_size(&jb); if (!mem_new(&s->m, nv + z.accelerationStructureSize + 256 + n * 4)) break;
      s->g.verts = MEM_AT(s->m); s->g.tris = s->g.verts + nv + ((z.accelerationStructureSize + 255) & ~(VkDeviceSize)255); send(MEM_BUF(s->m), s->m.off, v, n * 36); send(MEM_BUF(s->m), s->m.off + (s->g.tris - s->g.verts), t, n * 4);
      tri_geo(&jb, s->g.verts, 3 * n, 0, n); s->addr = tree_new(&jb, &z, MEM_BUF(s->m), s->m.off + nv, &s->as); s->n = n; gc[nstreet++] = s->g;
    }
  }
  put(&m_blocks, gb, nblocks * sizeof *gb); put(&m_cells, gc, nstreet * sizeof *gc); free(gb); free(gc); free(v); free(t);
}

/* ------------------------------------------------------------------ bridges and banks: the same for all of them within a mile or so */
static Street *span; static int nspan = -1;
static int by_span(const void *a, const void *b) { const Bridge *p = &bridges[*(const int *)a], *q = &bridges[*(const int *)b]; long x = lround(p->lat / CELL) * 100000 + lround(p->lon / CELL), y = lround(q->lat / CELL) * 100000 + lround(q->lon / CELL); return x < y ? -1 : x > y ? 1 : *(const int *)a - *(const int *)b; }
static int town_by(double la, double lo) { int i; for (i = 0; i < 5; i++) if (cover_at(la + (i == 1 ? .0015 : i == 2 ? -.0015 : 0), lo + (i == 3 ? .0015 : i == 4 ? -.0015 : 0), 10) == C_BUILT) return 1; return 0; }
static const unsigned char SIDE[6][4] = { { 4, 5, 1, 0 }, { 5, 6, 2, 1 }, { 6, 7, 3, 2 }, { 7, 4, 0, 3 }, { 7, 6, 5, 4 }, { 0, 1, 2, 3 } };
static void find_bridges(void)
{
  int *o, a, b, i, j, k, f, n, cap = 0; GSlab *gs; GCell *gc; float (*v)[3] = NULL; uint32_t *t = NULL;
  if (nspan >= 0) return;
  nspan = 0; if (!nslabs) return;
  o = malloc(nbridges * sizeof *o); for (i = 0; i < nbridges; i++) o[i] = i;
  qsort(o, nbridges, sizeof *o, by_span); span = calloc(nbridges, sizeof *span); gs = calloc(nslabs, sizeof *gs); gc = calloc(nbridges, sizeof *gc);
  for (a = 0; a < nbridges; a = b) {
    const Bridge *p = &bridges[o[a]]; Street *s = &span[nspan]; long c = lround(p->lat / CELL) * 100000 + lround(p->lon / CELL); s->mid = p->at; n = 0;
    for (b = a; b < nbridges && lround(bridges[o[b]].lat / CELL) * 100000 + lround(bridges[o[b]].lon / CELL) == c; b++) {
      const Bridge *q = &bridges[o[b]]; V3 at = vsub(q->at, s->mid); int lit = town_by(q->lat, q->lon); s->r = fmax(s->r, vlen(vsub(q->mid, s->mid)) + q->r);
      if (n + 12 * q->n > cap) { cap = 2 * (n + 12 * q->n); v = realloc(v, cap * 36); t = realloc(t, cap * 4); }
      for (j = q->first; j < q->first + q->n; j++) {
        const Slab *l = &slabs[j]; GSlab *g = &gs[j]; V3 w[8]; f3(g->at, at); f3(g->e, q->f.e); f3(g->n, q->f.n); f3(g->u, q->f.u); memcpy(g->a, l->a, 8); memcpy(g->b, l->b, 8); g->s0 = l->s0; g->left = l->left; g->right = l->right; g->alt = l->msl; g->x = fmod(l->lon * 88000, 512); g->y = fmod(l->lat * 111000, 512); g->lit = lit; g->kind = l->kind; g->cls = l->cls; g->lanes = l->lanes; g->ramp = l->ramp; g->of = l->of;
        for (k = 0; k < 8; k++) w[k] = vmad(vmad(vmad(at, q->f.e, l->c[k][0]), q->f.n, l->c[k][1]), q->f.u, l->c[k][2]);
        for (f = 0; f < 6; f++) if (!(l->skip >> f & 1)) { const unsigned char *z = SIDE[f]; OUT(w[z[0]], w[z[1]], w[z[2]], (uint32_t)j | (uint32_t)f << 28); OUT(w[z[0]], w[z[2]], w[z[3]], (uint32_t)j | (uint32_t)f << 28); }
      }
    }
    if (n) {
      Job jb; VkAccelerationStructureBuildSizesInfoKHR z; VkDeviceSize nv = (n * 36 + 255) & ~255; tri_geo(&jb, 1, 3 * n, 0, n); z = geo_size(&jb); if (!mem_new(&s->m, nv + z.accelerationStructureSize + 256 + n * 4)) break;
      s->g.verts = MEM_AT(s->m); s->g.tris = s->g.verts + nv + ((z.accelerationStructureSize + 255) & ~(VkDeviceSize)255); send(MEM_BUF(s->m), s->m.off, v, n * 36); send(MEM_BUF(s->m), s->m.off + (s->g.tris - s->g.verts), t, n * 4);
      tri_geo(&jb, s->g.verts, 3 * n, 0, n); s->addr = tree_new(&jb, &z, MEM_BUF(s->m), s->m.off + nv, &s->as); s->n = n; gc[nspan++] = s->g;
    }
  }
  put(&m_slabs, gs, nslabs * sizeof *gs); put(&m_spans, gc, nspan * sizeof *gc); free(gs); free(gc); free(v); free(t); free(o);
}

/* ------------------------------------------------------------------ pictures the card keeps, and the steps of a frame */
typedef struct { VkImage i; VkDeviceMemory m; VkImageView v; int w, h; } Img;
enum { I_ALB, I_NRM0, I_NRM1, I_OWN, I_Z0, I_Z1, I_RAW, I_HIST0, I_HIST1, I_MOM0, I_MOM1, I_TA, I_TB, I_TAA0, I_TAA1, I_SUM, I_SCREEN, NIMG };
enum { L_SUN, L_MANY, L_SKY, L_LIGHT, NLUT };
static Img img[NIMG], lut[NLUT]; static int iw, ih; static VkSampler smp, smp_round; static VkDescriptorSetLayout dsl; static VkDescriptorPool dpool; static VkPipelineLayout pl; enum { P_TRACE, P_TIME, P_SMOOTH, P_MIX, P_HOLD, P_SHOW, P_LUTS, NPIPE }; static VkPipeline pipes[NPIPE];
static VkSurfaceKHR surf; static VkSwapchainKHR chain; static VkSemaphore sdone[8]; static uint32_t nsimg; static int sw, sh, stale, onto;      /* onto: there is somewhere to show it */ static VkAccelerationStructureKHR top; static Mem m_top; static int top_n; static Buf over, back; static int *was_lo, *was_hi; static uint32_t *over_px; static int ow, oh;

static void img_free(Img *g) { if (g->v) vkDestroyImageView(dev, g->v, NULL); if (g->i) vkDestroyImage(dev, g->i, NULL); if (g->m) vkFreeMemory(dev, g->m, NULL); memset(g, 0, sizeof *g); }
static int img_new(Img *g, int w, int h, VkFormat f)
{
  VkImageCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = f, .extent = { w, h, 1 }, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT }; VkMemoryRequirements r; VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
  VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = f, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } }; VkImageMemoryBarrier b = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .subresourceRange = vi.subresourceRange }; VkClearColorValue c = { { 0 } };
  img_free(g); g->w = w; g->h = h; if (!OK(vkCreateImage(dev, &ci, NULL, &g->i))) return 0;
  vkGetImageMemoryRequirements(dev, g->i, &r); ai.allocationSize = r.size; ai.memoryTypeIndex = mem_type(r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT); if (!OK(vkAllocateMemory(dev, &ai, NULL, &g->m)) || !OK(vkBindImageMemory(dev, g->i, g->m, 0))) return 0;
  vi.image = b.image = g->i; if (!OK(vkCreateImageView(dev, &vi, NULL, &g->v))) return 0;
  begin(); vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b); vkCmdClearColorImage(cb, g->i, VK_IMAGE_LAYOUT_GENERAL, &c, 1, &vi.subresourceRange); return 1;
}
static void all_quiet(void) { if (recording) { submit(VK_NULL_HANDLE, VK_NULL_HANDLE); } wait_frame(0); wait_frame(1); OK(vkQueueWaitIdle(queue)); }

static void sets_write(void)                                                 /* two of them, with this frame's and the last frame's pictures the other way about */
{
  int s, i; for (s = 0; s < NF; s++) {
    static const struct { int b, a, o; } S[] = { { 8, I_ALB, I_ALB }, { 9, I_NRM0, I_NRM1 }, { 10, I_OWN, I_OWN }, { 11, I_Z0, I_Z1 }, { 12, I_RAW, I_RAW }, { 13, I_Z1, I_Z0 }, { 14, I_NRM1, I_NRM0 }, { 15, I_HIST0, I_HIST1 }, { 16, I_HIST1, I_HIST0 }, { 17, I_MOM0, I_MOM1 }, { 18, I_MOM1, I_MOM0 }, { 19, I_TA, I_TA }, { 20, I_TB, I_TB }, { 21, I_TAA0, I_TAA1 }, { 23, I_SUM, I_SUM }, { 24, I_SCREEN, I_SCREEN } };
    VkDescriptorImageInfo ii[32]; VkWriteDescriptorSet w[40]; VkDescriptorBufferInfo bi[2] = { { fr[s].uni.b, 0, sizeof(GFrame) }, { fr[s].holes.b, 0, 64 } }; int n = 0, k = 0;
#define WR(b_, e_, t_) w[n++] = (VkWriteDescriptorSet){ .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = fr[s].set, .dstBinding = b_, .dstArrayElement = e_, .descriptorCount = 1, .descriptorType = t_ }
    WR(0, 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER); w[n - 1].pBufferInfo = &bi[0]; WR(2, 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER); w[n - 1].pBufferInfo = &bi[1];
    for (i = 0; i < NLUT; i++) { ii[k] = (VkDescriptorImageInfo){ i == L_SKY ? smp_round : smp, lut[i].v, VK_IMAGE_LAYOUT_GENERAL }; WR(3 + i, 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER); w[n - 1].pImageInfo = &ii[k]; WR(7, i, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE); w[n - 1].pImageInfo = &ii[k++]; }
    for (i = 0; i < COUNT(S); i++) { ii[k] = (VkDescriptorImageInfo){ smp, img[s ? S[i].o : S[i].a].v, VK_IMAGE_LAYOUT_GENERAL }; WR(S[i].b, 0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE); w[n - 1].pImageInfo = &ii[k++]; }
    ii[k] = (VkDescriptorImageInfo){ smp, img[s ? I_TAA0 : I_TAA1].v, VK_IMAGE_LAYOUT_GENERAL }; WR(22, 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER); w[n - 1].pImageInfo = &ii[k++]; ii[k] = (VkDescriptorImageInfo){ smp, img[s ? I_TAA1 : I_TAA0].v, VK_IMAGE_LAYOUT_GENERAL }; WR(25, 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER); w[n - 1].pImageInfo = &ii[k++];
    vkUpdateDescriptorSets(dev, n, w, 0, NULL);
  }
}
static int history;                                                          /* is there a last frame to go by */
static int sized(int w, int h)
{
  static const VkFormat F[NIMG] = { [I_Z0] = VK_FORMAT_R32G32_SFLOAT, [I_Z1] = VK_FORMAT_R32G32_SFLOAT, [I_SUM] = VK_FORMAT_R32G32B32A32_SFLOAT, [I_SCREEN] = VK_FORMAT_R8G8B8A8_UNORM }; int i;
  if (w == iw && h == ih) return 1;
  all_quiet(); for (i = 0; i < NIMG; i++) if (!img_new(&img[i], w, h, F[i] ? F[i] : VK_FORMAT_R16G16B16A16_SFLOAT)) return 0;
  buf_free(&over); if (!buf_new(&over, (VkDeviceSize)w * h * 4, ON_CARD)) return 0; begin(); vkCmdFillBuffer(cb, over.b, 0, VK_WHOLE_SIZE, 0); wall_();
  free(over_px); free(over_lo); free(over_hi); free(was_lo); free(was_hi); over_px = calloc((size_t)w * h, 4); over_lo = malloc(h * sizeof(int)); over_hi = malloc(h * sizeof(int)); was_lo = malloc(h * sizeof(int)); was_hi = malloc(h * sizeof(int)); ow = w; oh = h; for (i = 0; i < h; i++) { over_lo[i] = was_lo[i] = w; over_hi[i] = was_hi[i] = 0; }
  iw = w; ih = h; history = 0; sets_write(); return 1;
}
/* somewhere to draw the writing: clear, but for what is drawn. con.c says which part of each row it has touched */
uint32_t *rt_over(int w, int h) { int y; if (!sized(w, h)) return NULL; for (y = 0; y < h; y++) { if (over_lo[y] < over_hi[y]) memset(over_px + (size_t)y * w + over_lo[y], 0, (over_hi[y] - over_lo[y]) * 4); over_lo[y] = w; over_hi[y] = 0; } return over_px; }
static void send_over(void)
{
  int y, n = 0; static VkBufferCopy *c; static int cc; if (cc < oh) c = realloc(c, (cc = oh) * sizeof *c);
  VkDeviceSize need = 0; for (y = 0; y < oh; y++) { int a = over_lo[y] < was_lo[y] ? over_lo[y] : was_lo[y], b = over_hi[y] > was_hi[y] ? over_hi[y] : was_hi[y]; if (a < b) need += (b - a) * 4; }
  if (!need) return;
  if (fr[fi].at + need + 64 > STAGE) flush();
  for (y = 0; y < oh; y++) { int a = over_lo[y] < was_lo[y] ? over_lo[y] : was_lo[y], b = over_hi[y] > was_hi[y] ? over_hi[y] : was_hi[y]; if (a < b) { memcpy(stage((b - a) * 4, &c[n].srcOffset), over_px + (size_t)y * ow + a, (b - a) * 4); c[n].dstOffset = ((VkDeviceSize)y * ow + a) * 4; c[n++].size = (b - a) * 4; } was_lo[y] = over_lo[y]; was_hi[y] = over_hi[y]; }
  vkCmdCopyBuffer(cb, fr[fi].stage.b, over.b, n, c); wall_();
}

static void step(int p, int w, int h, int a, int b) { int c[4] = { a, b, 0, 0 }; if (p == P_LUTS) { c[2] = a; c[0] = 0; } vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipes[p]); vkCmdPushConstants(cb, pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, 16, c); vkCmdDispatch(cb, (w + 7) / 8, (h + 7) / 8, 1); wall_(); if (getenv("PW_STEPS")) { double t = now(); flush(); fprintf(stderr, "step %d %.1f\n", p, now() - t); vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &fr[fi].set, 0, NULL); } }

/* ------------------------------------------------------------------ starting up */
static int pipe_new(int i, const uint32_t *code, size_t n)
{
  VkShaderModuleCreateInfo si = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = n, .pCode = code }; VkShaderModule sm; VkComputePipelineCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .layout = pl, .stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .pName = "main" } }; int ok;
  if (!OK(vkCreateShaderModule(dev, &si, NULL, &sm))) return 0;
  ci.stage.module = sm; ok = OK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &ci, NULL, &pipes[i])); vkDestroyShaderModule(dev, sm, NULL); return ok;
}
/* The driver turns the programs into the card's own code. It keeps the result, but the first time that takes seconds, so it
   is done to one side while the processor draws */
static const struct { int i; const uint32_t *code; size_t n; } PROG[] = { { P_TRACE, SPV_TRACE, sizeof SPV_TRACE }, { P_TIME, SPV_TIME, sizeof SPV_TIME }, { P_SMOOTH, SPV_SMOOTH, sizeof SPV_SMOOTH }, { P_MIX, SPV_MIX, sizeof SPV_MIX }, { P_HOLD, SPV_HOLD, sizeof SPV_HOLD }, { P_SHOW, SPV_SHOW, sizeof SPV_SHOW }, { P_LUTS, SPV_LUTS, sizeof SPV_LUTS } };
static pthread_t maker[COUNT(PROG)]; static int nmaker; static _Atomic int made, unmade;
static void *make_pipe(void *k_) { int k = (int)(intptr_t)k_; if (!pipe_new(PROG[k].i, PROG[k].code, PROG[k].n)) unmade++; made++; return NULL; }
static void pipes_begin(void) { int k; for (k = 0; k < (int)COUNT(PROG); k++) if (pthread_create(&maker[nmaker], NULL, make_pipe, (void *)(intptr_t)k)) make_pipe((void *)(intptr_t)k); else nmaker++; }
static int pipes_end(void) { while (nmaker) pthread_join(maker[--nmaker], NULL); return !unmade; }
#ifndef PW_DRM
static VkImage simg[8];
static int chain_new(int w, int h)
{
  VkSurfaceCapabilitiesKHR c; VkSwapchainCreateInfoKHR ci = { .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, .surface = surf, .imageFormat = VK_FORMAT_B8G8R8A8_UNORM, .imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR, .imageArrayLayers = 1, .imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT, .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, .presentMode = VK_PRESENT_MODE_FIFO_KHR, .clipped = VK_TRUE }; VkSwapchainKHR old = chain; uint32_t i;
  all_quiet(); if (!OK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(pd, surf, &c))) return 0;
  if (c.currentExtent.width != 0xffffffffu) { w = c.currentExtent.width; h = c.currentExtent.height; } if (!w || !h) return 0;
  ci.imageExtent.width = w; ci.imageExtent.height = h; ci.minImageCount = c.minImageCount < 3 && (!c.maxImageCount || c.maxImageCount >= 3) ? 3 : c.minImageCount; ci.preTransform = c.currentTransform; ci.oldSwapchain = old; if (!(c.supportedCompositeAlpha & ci.compositeAlpha)) ci.compositeAlpha = c.supportedCompositeAlpha & -c.supportedCompositeAlpha;
  if (!OK(vkCreateSwapchainKHR(dev, &ci, NULL, &chain))) { chain = VK_NULL_HANDLE; nsimg = 0; if (old) vkDestroySwapchainKHR(dev, old, NULL); return 0; }
  if (old) vkDestroySwapchainKHR(dev, old, NULL);
  nsimg = COUNT(simg); vkGetSwapchainImagesKHR(dev, chain, &nsimg, simg); sw = w; sh = h; stale = 0;
  for (i = 0; i < nsimg; i++) { VkSemaphoreCreateInfo s = { .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO }; if (sdone[i]) vkDestroySemaphore(dev, sdone[i], NULL); vkCreateSemaphore(dev, &s, NULL, &sdone[i]); }
  return 1;
}
#else
/* With no window there is no swapchain either. These are SHEETS pictures of our own, in the card's memory, and the screen
   reads them from there: each is handed over as a dma-buf, laid out in a way that both the card and its screen know. If
   there is no such way, the pixels are copied here and pathwire_drm.c puts them up */
static Img sheet[SHEETS]; static Buf plain[SHEETS]; static VkSemaphore drawn; static uint64_t ndrawn, drawn_at[SHEETS]; static int can_share, direct; static uint32_t outside;
static PFN_vkGetMemoryFdKHR p_fd; static PFN_vkGetImageDrmFormatModifierPropertiesEXT p_mod;
static const char *const SHARE[4] = { VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME, VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME, VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME, VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME };
static int ways(uint64_t *o, int w, int h)                                   /* every layout that the card can draw in and the screen can read */
{
  uint64_t scr[128]; VkDrmFormatModifierPropertiesEXT m[128]; VkDrmFormatModifierPropertiesListEXT l = { .sType = VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_EXT, .drmFormatModifierCount = 128, .pDrmFormatModifierProperties = m }; VkFormatProperties2 f = { .sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2, .pNext = &l }; int ns = screen_layouts(scr, 128), j, n = 0; uint32_t i;
  if (ns) vkGetPhysicalDeviceFormatProperties2(pd, VK_FORMAT_B8G8R8A8_UNORM, &f); else return 0;
  for (i = 0; i < l.drmFormatModifierCount; i++) {
    VkPhysicalDeviceImageDrmFormatModifierInfoEXT mi = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_DRM_FORMAT_MODIFIER_INFO_EXT, .drmFormatModifier = m[i].drmFormatModifier }; VkPhysicalDeviceExternalImageFormatInfo xi = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO, .pNext = &mi, .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT };
    VkPhysicalDeviceImageFormatInfo2 fi2 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2, .pNext = &xi, .format = VK_FORMAT_B8G8R8A8_UNORM, .type = VK_IMAGE_TYPE_2D, .tiling = VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT, .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT }; VkExternalImageFormatProperties xp = { .sType = VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES }; VkImageFormatProperties2 ip = { .sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2, .pNext = &xp };
    if (m[i].drmFormatModifierPlaneCount != 1 || !(m[i].drmFormatModifierTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT)) continue;
    for (j = 0; j < ns && scr[j] != m[i].drmFormatModifier; j++) ;
    if (j == ns || vkGetPhysicalDeviceImageFormatProperties2(pd, &fi2, &ip) != VK_SUCCESS || !(xp.externalMemoryProperties.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT) || (int)ip.imageFormatProperties.maxExtent.width < w || (int)ip.imageFormatProperties.maxExtent.height < h) continue;
    o[n++] = m[i].drmFormatModifier;
  }
  return n;
}
static int sheet_new(Img *g, int w, int h, const uint64_t *mod, int nmod)
{
  VkImageDrmFormatModifierListCreateInfoEXT ml = { .sType = VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_LIST_CREATE_INFO_EXT, .drmFormatModifierCount = nmod, .pDrmFormatModifiers = mod }; VkExternalMemoryImageCreateInfo xi = { .sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, .pNext = &ml, .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT };
  VkImageCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .pNext = nmod ? &xi : NULL, .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_B8G8R8A8_UNORM, .extent = { w, h, 1 }, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = nmod ? VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT : VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | (nmod ? 0 : VK_IMAGE_USAGE_TRANSFER_SRC_BIT) };
  VkMemoryDedicatedAllocateInfo da = { .sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO }; VkExportMemoryAllocateInfo xa = { .sType = VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO, .pNext = &da, .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT }; VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = nmod ? &xa : NULL }; VkMemoryRequirements r; int t;
  img_free(g); g->w = w; g->h = h; if (!OK(vkCreateImage(dev, &ci, NULL, &g->i))) return 0;
  vkGetImageMemoryRequirements(dev, g->i, &r); da.image = g->i; ai.allocationSize = r.size; if ((t = mem_type(r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) < 0 && (t = mem_type(r.memoryTypeBits, 0)) < 0) return 0;
  ai.memoryTypeIndex = t; return OK(vkAllocateMemory(dev, &ai, NULL, &g->m)) && OK(vkBindImageMemory(dev, g->i, g->m, 0));
}
/* picture i goes from being drawn to being read by the screen, or is fetched here */
static void sheet_over(int i)
{
  VkImageMemoryBarrier b = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcQueueFamilyIndex = direct ? qf : VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = direct ? outside : VK_QUEUE_FAMILY_IGNORED, .image = sheet[i].i, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 }, .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, .newLayout = direct ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = direct ? 0 : VK_ACCESS_TRANSFER_READ_BIT };
  VkBufferImageCopy c = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { sw, sh, 1 } }; VkBufferMemoryBarrier h = { .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .buffer = plain[i].b, .size = VK_WHOLE_SIZE, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT };
  vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, direct ? VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT : VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
  if (!direct) { vkCmdCopyImageToBuffer(cb, sheet[i].i, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, plain[i].b, 1, &c); vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, NULL, 1, &h, 0, NULL); }
}
static void sheet_under(int i)                                               /* and back. What was on it does not matter */
{
  VkImageMemoryBarrier b = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = sheet[i].i, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 }, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT };
  vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}
static void sheets_free(void) { int i; screen_quiet(); for (i = 0; i < SHEETS; i++) { img_free(&sheet[i]); buf_free(&plain[i]); } nsimg = 0; }
static int offer(int i)                                                      /* to the screen */
{
  VkImageDrmFormatModifierPropertiesEXT mp_ = { .sType = VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_PROPERTIES_EXT }; VkImageSubresource sub = { VK_IMAGE_ASPECT_MEMORY_PLANE_0_BIT_EXT, 0, 0 }; VkSubresourceLayout at; VkMemoryGetFdInfoKHR gi = { .sType = VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR, .memory = sheet[i].m, .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT }; int fd;
  if (!OK(p_mod(dev, sheet[i].i, &mp_)) || !OK(p_fd(dev, &gi, &fd))) return 0;
  vkGetImageSubresourceLayout(dev, sheet[i].i, &sub, &at); return screen_offer(i, sheet[i].w, sheet[i].h, fd, at.offset, at.rowPitch, mp_.drmFormatModifier);
}
static int chain_new(int w, int h)
{
  uint64_t mod[128]; int i, n; VkClearColorValue black = { { 0 } }; VkImageSubresourceRange all = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
  all_quiet(); sheets_free(); sw = w; sh = h; direct = can_share && (n = ways(mod, w, h)) > 0;
  if (direct) {
    for (i = 0; i < SHEETS && direct; i++) direct = sheet_new(&sheet[i], w, h, mod, n);
    if (direct) { begin(); for (i = 0; i < SHEETS; i++) { sheet_under(i); vkCmdClearColorImage(cb, sheet[i].i, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &all); sheet_over(i); } all_quiet(); }
    for (i = 0; i < SHEETS && direct; i++) direct = offer(i);
    if (!direct) sheets_free();
  }
  if (!direct) for (i = 0; i < SHEETS; i++) if (!sheet_new(&sheet[i], w, h, NULL, 0) || !buf_new(&plain[i], (VkDeviceSize)w * h * 4, TO_HERE)) { sheets_free(); return 0; }
  nsimg = SHEETS; stale = 0; return 1;
}
/* wait until picture i is finished. px: its pixels, or NULL where the screen reads them itself. This is called from another thread */
int rt_done(int i, const uint32_t **px)
{
  VkSemaphoreWaitInfo w = { .sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, .semaphoreCount = 1, .pSemaphores = &drawn, .pValues = &drawn_at[i] }; VkResult r; int k = 0;
  while ((r = vkWaitSemaphores(dev, &w, 1000000000ull)) == VK_TIMEOUT && k++ < 120) ;
  *px = direct ? NULL : (const uint32_t *)plain[i].p; return r == VK_SUCCESS;
}
#endif

int rt_start(void *x, uint32_t win, int must)
{
#ifdef PW_DRM
  const char *ie[1] = { 0 }, *de[7] = { VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME, VK_KHR_RAY_QUERY_EXTENSION_NAME, VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME }; const uint32_t nie = 0; uint32_t nde = 3;
#else
  const char *ie[2] = { VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_XCB_SURFACE_EXTENSION_NAME }, *de[4] = { VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME, VK_KHR_RAY_QUERY_EXTENSION_NAME, VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME, VK_KHR_SWAPCHAIN_EXTENSION_NAME }; const uint32_t nie = x ? 2 : 0, nde = x ? 4 : 3;
#endif
  VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "pathwire", .apiVersion = VK_API_VERSION_1_2 }; const char *lay = "VK_LAYER_KHRONOS_validation";
  VkInstanceCreateInfo ii = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app, .enabledExtensionCount = nie, .ppEnabledExtensionNames = ie, .enabledLayerCount = !!getenv("PW_VKCHECK"), .ppEnabledLayerNames = &lay }; VkPhysicalDevice all[16]; uint32_t n = 16, i, k; int best = -1, j;
  if (vkCreateInstance(&ii, NULL, &inst) != VK_SUCCESS) { if (must) con_print("no Vulkan driver here"); return 0; }
#ifdef PW_DRM
  (void)win;
#else
  if (x) { VkXcbSurfaceCreateInfoKHR si = { .sType = VK_STRUCTURE_TYPE_XCB_SURFACE_CREATE_INFO_KHR, .connection = x, .window = win }; if (!OK(vkCreateXcbSurfaceKHR(inst, &si, NULL, &surf))) return 0; }
#endif
  onto = !!x;
  if (vkEnumeratePhysicalDevices(inst, &n, all) < 0) n = 0;
  for (i = 0; i < n; i++) {
    VkPhysicalDeviceProperties p; VkExtensionProperties *e; uint32_t ne = 0; int has = 0, s; vkGetPhysicalDeviceProperties(all[i], &p); vkEnumerateDeviceExtensionProperties(all[i], NULL, &ne, NULL); e = malloc((ne + 1) * sizeof *e); vkEnumerateDeviceExtensionProperties(all[i], NULL, &ne, e);
    for (j = 0; j < 3; j++) for (k = 0; k < ne; k++) if (!strcmp(e[k].extensionName, de[j])) { has++; break; } free(e);
    s = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 3 : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2 : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU ? 0 : 1;
    if (has < 3 || p.apiVersion < VK_API_VERSION_1_2 || (!s && !must) || s <= best) continue;                         /* a card that is only the processor pretending is slower than render.c */
    best = s; pretend = !s; pd = all[i]; snprintf(rt_name, sizeof rt_name, "%s", p.deviceName); ns_tick = p.limits.timestampPeriod;
  }
  if (best < 0) { if (must) con_print("no graphics card here can trace rays"); return 0; }
  vkGetPhysicalDeviceMemoryProperties(pd, &mp);
  { VkPhysicalDeviceAccelerationStructurePropertiesKHR ap = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR }; VkPhysicalDeviceProperties2 p2 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &ap }; vkGetPhysicalDeviceProperties2(pd, &p2); scr_align = ap.minAccelerationStructureScratchOffsetAlignment > 256 ? ap.minAccelerationStructureScratchOffsetAlignment : 256; }
  { VkQueueFamilyProperties q[16]; n = 16; vkGetPhysicalDeviceQueueFamilyProperties(pd, &n, q); for (qf = 0; qf < n; qf++) { VkBool32 can = VK_TRUE; if (surf) vkGetPhysicalDeviceSurfaceSupportKHR(pd, qf, surf, &can); if (q[qf].queueFlags & VK_QUEUE_COMPUTE_BIT && q[qf].queueFlags & VK_QUEUE_GRAPHICS_BIT && can && q[qf].timestampValidBits) break; } if (qf == n) { if (must) con_print("the graphics card cannot draw to this window"); return 0; } }
#ifdef PW_DRM
  if (x) {                                                                   /* can it share its pictures with the screen? */
    VkExtensionProperties *e; uint32_t ne = 0; int has = 0; vkEnumerateDeviceExtensionProperties(pd, NULL, &ne, NULL); e = malloc((ne + 1) * sizeof *e); vkEnumerateDeviceExtensionProperties(pd, NULL, &ne, e);
    for (j = 0; j < 4; j++) for (k = 0; k < ne; k++) if (!strcmp(e[k].extensionName, SHARE[j])) { de[nde++] = SHARE[j]; has |= 1 << j; break; }
    can_share = (has & 7) == 7; outside = has & 8 ? VK_QUEUE_FAMILY_FOREIGN_EXT : VK_QUEUE_FAMILY_EXTERNAL; free(e);
  }
#endif
  { float one = 1; VkDeviceQueueCreateInfo qi = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = qf, .queueCount = 1, .pQueuePriorities = &one };
    VkPhysicalDeviceRayQueryFeaturesKHR rq = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR, .rayQuery = VK_TRUE }; VkPhysicalDeviceAccelerationStructureFeaturesKHR as = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR, .pNext = &rq, .accelerationStructure = VK_TRUE };
    VkPhysicalDeviceVulkan12Features v12 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, .pNext = &as, .bufferDeviceAddress = VK_TRUE, .scalarBlockLayout = VK_TRUE, .timelineSemaphore = VK_TRUE }; VkPhysicalDeviceFeatures2 f2 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &v12, .features = { .shaderInt64 = VK_TRUE, .shaderFloat64 = VK_TRUE, .shaderStorageImageExtendedFormats = VK_TRUE } };
    VkDeviceCreateInfo di = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &f2, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qi, .enabledExtensionCount = nde, .ppEnabledExtensionNames = de }; if (!OK(vkCreateDevice(pd, &di, NULL, &dev))) return 0; }
  vkGetDeviceQueue(dev, qf, 0, &queue);
#define GET(v, n_) if (!(v = (PFN_##n_)vkGetDeviceProcAddr(dev, #n_))) return 0
  GET(p_sizes, vkGetAccelerationStructureBuildSizesKHR); GET(p_create, vkCreateAccelerationStructureKHR); GET(p_destroy, vkDestroyAccelerationStructureKHR); GET(p_build, vkCmdBuildAccelerationStructuresKHR); GET(p_addr, vkGetAccelerationStructureDeviceAddressKHR);
#ifdef PW_DRM
  if (can_share) { GET(p_fd, vkGetMemoryFdKHR); GET(p_mod, vkGetImageDrmFormatModifierPropertiesEXT); }
  { VkSemaphoreTypeCreateInfo ti = { .sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO, .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE }; VkSemaphoreCreateInfo si = { .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, .pNext = &ti }; if (!OK(vkCreateSemaphore(dev, &si, NULL, &drawn))) return 0; }
#endif
  { VkCommandPoolCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, .queueFamilyIndex = qf }; VkQueryPoolCreateInfo qi = { .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_TIMESTAMP, .queryCount = 2 * NF }; if (!OK(vkCreateCommandPool(dev, &ci, NULL, &pool)) || !OK(vkCreateQueryPool(dev, &qi, NULL, &times))) return 0; }
  { VkSamplerCreateInfo si = { .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR, .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE }; vkCreateSampler(dev, &si, NULL, &smp); si.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT; vkCreateSampler(dev, &si, NULL, &smp_round); }
  { VkDescriptorSetLayoutBinding b[26]; VkDescriptorSetLayoutCreateInfo li = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 26, .pBindings = b }; VkDescriptorPoolSize ps[5] = { { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, NF }, { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, NF }, { VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, NF }, { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 6 * NF }, { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 20 * NF } }; VkDescriptorPoolCreateInfo pi = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = NF, .poolSizeCount = 5, .pPoolSizes = ps };
    VkPushConstantRange pc = { VK_SHADER_STAGE_COMPUTE_BIT, 0, 16 }; VkPipelineLayoutCreateInfo pi2 = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pc };
    for (i = 0; i < 26; i++) b[i] = (VkDescriptorSetLayoutBinding){ i, i == 0 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : i == 1 ? VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR : i == 2 ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : i < 7 || i == 22 || i == 25 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, i == 7 ? 4 : 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL };
    if (!OK(vkCreateDescriptorSetLayout(dev, &li, NULL, &dsl)) || !OK(vkCreateDescriptorPool(dev, &pi, NULL, &dpool)) || !OK(vkCreatePipelineLayout(dev, &pi2, NULL, &pl))) return 0; }
  for (i = 0; i < NF; i++) {
    VkCommandBufferAllocateInfo ca = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 }; VkFenceCreateInfo fc = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO }; VkSemaphoreCreateInfo sc = { .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO }; VkDescriptorSetAllocateInfo da = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = dpool, .descriptorSetCount = 1, .pSetLayouts = &dsl };
    if (!OK(vkAllocateCommandBuffers(dev, &ca, &fr[i].cb)) || !OK(vkCreateFence(dev, &fc, NULL, &fr[i].fence)) || !OK(vkCreateSemaphore(dev, &sc, NULL, &fr[i].got)) || !OK(vkAllocateDescriptorSets(dev, &da, &fr[i].set)) || !buf_new(&fr[i].stage, STAGE, FROM_HERE) || !buf_new(&fr[i].uni, sizeof(GFrame), FROM_HERE) || !buf_new(&fr[i].holes, 64, TO_HERE)) return 0;
  }
  pipes_begin();
  begin();
  { uint16_t ix[NTRI][3]; int a, e, u, v, t = 0; Job jb; for (v = 0; v < M; v++) for (u = 0; u < M; u++) { a = v * (M + 1) + u; if ((u ^ v) & 1) { uint16_t q[2][3] = { { a, a + 1, a + M + 1 }, { a + 1, a + M + 2, a + M + 1 } }; memcpy(ix[t], q, 12); } else { uint16_t q[2][3] = { { a, a + 1, a + M + 2 }, { a, a + M + 2, a + M + 1 } }; memcpy(ix[t], q, 12); } t += 2; }
    for (e = 0; e < 4 * M; e++) { int f = (e + 1) % (4 * M), R[2] = { e, f }, s = (M + 1) * (M + 1); for (a = 0; a < 2; a++) { int z = R[a] / M, y = R[a] % M; R[a] = z == 0 ? y : z == 1 ? y * (M + 1) + M : z == 2 ? M * (M + 1) + M - y : (M - y) * (M + 1); } { uint16_t q[2][3] = { { R[0], s + e, R[1] }, { R[1], s + e, s + f } }; memcpy(ix[t], q, 12); } t += 2; }
    if (!put(&m_index, ix, sizeof ix) || !mem_new(&m_patches, MAXSLOT * sizeof(GPatch))) return 0; tri_geo(&jb, 1, NV, MEM_AT(m_index), NTRI); patch_size = geo_size(&jb); }
  if (!buf_new(&scratch, ((patch_size.buildScratchSize + scr_align) & ~(scr_align - 1)) * 48 + scr_align, ON_CARD)) return 0;
  for (j = 0; j < MAXSLOT; j++) slots[nslot++] = MAXSLOT - 1 - j;
  { unsigned char f[256 * FONT_H]; for (j = 0; j < 256; j++) memcpy(f + j * FONT_H, font_glyph(j), FONT_H); if (!put(&m_font, f, sizeof f)) return 0; }
  if (!send_layers() || !send_blue() || !img_new(&lut[L_SUN], 256, 64, VK_FORMAT_R16G16B16A16_SFLOAT) || !img_new(&lut[L_MANY], 48, 32, VK_FORMAT_R16G16B16A16_SFLOAT) || !img_new(&lut[L_SKY], 192, 128, VK_FORMAT_R16G16B16A16_SFLOAT) || !img_new(&lut[L_LIGHT], 128, 1, VK_FORMAT_R16G16B16A16_SFLOAT)) return 0;
  flush(); if (lost) return 0;
  trees_start(); return 1;
}
int rt_ready(int wait) { if (rt_on) return 1; if (!wait && made < (int)COUNT(PROG)) return 0; if (!pipes_end()) return -1; rt_on = 1; return 1; }
/* everything is given back in order: a driver may still be busy with it on threads of its own when the program ends */
void rt_stop(void)
{
  int i; pipes_end(); if (!rt_on) return;
  rt_on = 0; all_quiet(); vkDeviceWaitIdle(dev);
#ifdef PW_DRM
  sheets_free(); vkDestroySemaphore(dev, drawn, NULL);
#endif
  if (chain) vkDestroySwapchainKHR(dev, chain, NULL);
  for (i = 0; i < COUNT(sdone); i++) if (sdone[i]) vkDestroySemaphore(dev, sdone[i], NULL);
  for (i = 0; i < NPIPE; i++) vkDestroyPipeline(dev, pipes[i], NULL);
  vkDestroyPipelineLayout(dev, pl, NULL); vkDestroyDescriptorPool(dev, dpool, NULL); vkDestroyDescriptorSetLayout(dev, dsl, NULL); vkDestroySampler(dev, smp, NULL); vkDestroySampler(dev, smp_round, NULL);
  while (nalive) p_destroy(dev, alive[--nalive], NULL);
  for (i = 0; i < NIMG; i++) img_free(&img[i]);
  for (i = 0; i < NLUT; i++) img_free(&lut[i]);
  for (i = 0; i < NF; i++) { vkDestroyFence(dev, fr[i].fence, NULL); vkDestroySemaphore(dev, fr[i].got, NULL); buf_free(&fr[i].stage); buf_free(&fr[i].uni); buf_free(&fr[i].ins); buf_free(&fr[i].holes); }
  buf_free(&over); buf_free(&back); buf_free(&scratch); for (i = 0; i < nchunk; i++) buf_free(&chunk[i].b);
  vkDestroyQueryPool(dev, times, NULL); vkDestroyCommandPool(dev, pool, NULL); vkDestroyDevice(dev, NULL);
  if (surf) vkDestroySurfaceKHR(inst, surf, NULL);
  vkDestroyInstance(inst, NULL);
}

/* ------------------------------------------------------------------ a frame */
static double halton(int i, int b) { double f = 1, r = 0; for (; i > 0; i /= b) r += (f /= b) * (i % b); return r; }
static int set_now, frames, stills; static uint32_t holes_, sea_; static GFrame last_; static Fix last_eye; static double air_was = -1;

static void find_all(void)                                                   /* where everything is from the eye: the top of the tree */
{
  VkAccelerationStructureInstanceKHR *in; int i, k, n = 0, room = nshow + nents + nstreet + nspan + 1, nt = 0; Job j; VkAccelerationStructureBuildSizesInfoKHR z; VkWriteDescriptorSetAccelerationStructureKHR wa = { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR, .accelerationStructureCount = 1, .pAccelerationStructures = &top }; VkWriteDescriptorSet w = { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .pNext = &wa, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR };
  for (i = 0; i < nwoods; i++) nt += woods[i]->live; room += nt;
  if (fr[fi].ins.size < room * sizeof *in) { buf_free(&fr[fi].ins); if (!buf_new(&fr[fi].ins, 2 * room * sizeof *in, FROM_HERE)) return; } in = (void *)fr[fi].ins.p;
#define INST(X_, Y_, Z_, O_, id_, mask_, kind_, addr_) do { V3 c_[4] = { X_, Y_, Z_, O_ }; VkAccelerationStructureInstanceKHR q_; int r_; for (r_ = 0; r_ < 4; r_++) { q_.transform.matrix[0][r_] = c_[r_].x; q_.transform.matrix[1][r_] = c_[r_].y; q_.transform.matrix[2][r_] = c_[r_].z; } q_.instanceCustomIndex = id_; q_.mask = mask_; q_.instanceShaderBindingTableRecordOffset = kind_; q_.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR; q_.accelerationStructureReference = addr_; in[n++] = q_; } while (0)
  for (i = 0; i < nshow; i++) if (show[i]->addr) INST(v3(1, 0, 0), v3(0, 1, 0), v3(0, 0, 1), vsub(show[i]->mid, view.eyed), show[i]->slot, 1, 1, show[i]->addr);
  for (i = 0; i < nents; i++) { Ent *e = &ents[i]; e->rel = fix_sub(&e->fix, &view.eye); if (e->hide || (k = ent_mesh[i]) < 0 || e->r * view.fy < .2 * (vlen(vadd(e->rel, e->mid)) - e->r)) continue; INST(vmul(e->bx, e->sc[0]), vmul(e->by, e->sc[1]), vmul(e->bz, e->sc[2]), e->rel, i, 2, 2, mesh[k]->addr); }
  if (VAR(V_BLOCKS)) for (i = 0; i < nstreet; i++) { V3 o = vsub(street[i].mid, view.eyed); if (vlen(o) < 2e6) INST(v3(1, 0, 0), v3(0, 1, 0), v3(0, 0, 1), o, i, 4, 3, street[i].addr); }
  if (VAR(V_ROADS)) for (i = 0; i < nspan; i++) { V3 o = vsub(span[i].mid, view.eyed); if (vlen(o) - span[i].r < 1.25 * UP * view.fy * (view.h ? (double)win_h / view.h : 1)) INST(v3(1, 0, 0), v3(0, 1, 0), v3(0, 0, 1), o, i, 4, 5, span[i].addr); }
  for (i = 0; i < nwoods; i++) { const Wood *o = woods[i]; V3 q = vsub(o->mid, view.eyed); for (k = 0; k < o->live; k++) { VkAccelerationStructureInstanceKHR z_; const float *m = o->m[k]; uint32_t id; V3 a = v3(q.x + m[3], q.y + m[7], q.z + m[11]), z = v3(m[2], m[6], m[10]); double l = vdot(z, z), u = clampd(-vdot(a, z) / l, .2, 1), g; V3 b = vmad(a, z, u); if ((g = vdot(b, b)) < l * .16 && g < 400) continue;      /* not one the eye is in, or nearly */
    memcpy(&id, m + 12, 4); if (g < NEAR_TREE * NEAR_TREE) id |= 8; memcpy(z_.transform.matrix, m, 48); z_.transform.matrix[0][3] = a.x; z_.transform.matrix[1][3] = a.y; z_.transform.matrix[2][3] = a.z; z_.instanceCustomIndex = id; z_.mask = 8; z_.instanceShaderBindingTableRecordOffset = 4; z_.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR; z_.accelerationStructureReference = kinds[id & 15].addr; in[n++] = z_; } }
  build_now(); memset(&j, 0, sizeof j); j.g = (VkAccelerationStructureGeometryKHR){ .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR, .geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR, .geometry.instances = { .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR, .data.deviceAddress = fr[fi].ins.addr } };
  j.b = (VkAccelerationStructureBuildGeometryInfoKHR){ .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR, .type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR, .flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR, .mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR, .geometryCount = 1 }; j.r.primitiveCount = n;
  if (n > top_n || !top) { j.r.primitiveCount = top_n = 2 * n + 256; z = geo_size(&j); later(&m_top, &top); if (!mem_new(&m_top, z.accelerationStructureSize)) return; tree_new(&j, &z, MEM_BUF(m_top), m_top.off, &top); jobs[njob - 1].r.primitiveCount = n; }
  else { VkDeviceSize need; z = geo_size(&j); need = z.buildScratchSize + scr_align; (void)need; j.b.dstAccelerationStructure = top; j.b.scratchData.deviceAddress = (scratch.addr + scr_align - 1) & ~(scr_align - 1); jobs[njob++] = j; }
  build_now(); w.dstSet = fr[set_now].set; vkUpdateDescriptorSets(dev, 1, &w, 0, NULL); render_patches = nshow; if (getenv("PW_STEPS")) fprintf(stderr, "%d patches, %d trees, %d in all, %.0f MB on the card\n", nshow, nt, n, card_used / 1048576.); render_tris = nshow * NTRI;
}

#ifndef PW_DRM
static void present(void)                                                    /* the picture in I_SCREEN to the window; also ends the frame */
{
  uint32_t i = 0; VkResult r; VkImageMemoryBarrier b = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 }, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT };
  VkImageBlit c = { .srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .srcOffsets = { { 0, 0, 0 }, { iw, ih, 1 } }, .dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .dstOffsets = { { 0, 0, 0 }, { sw, sh, 1 } } }; VkPresentInfoKHR pi = { .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, .waitSemaphoreCount = 1, .swapchainCount = 1, .pSwapchains = &chain, .pImageIndices = &i };
  if (!surf || !chain) { submit(VK_NULL_HANDLE, VK_NULL_HANDLE); return; }
  r = vkAcquireNextImageKHR(dev, chain, 2000000000ull, fr[fi].got, VK_NULL_HANDLE, &i); if (r == VK_SUBOPTIMAL_KHR) stale = 1; else if (r != VK_SUCCESS) { stale = 1; submit(VK_NULL_HANDLE, VK_NULL_HANDLE); return; }
  b.image = simg[i]; vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
  vkCmdBlitImage(cb, img[I_SCREEN].i, VK_IMAGE_LAYOUT_GENERAL, simg[i], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c, VK_FILTER_NEAREST);
  b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b.dstAccessMask = 0; b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR; vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, NULL, 0, NULL, 1, &b);
  submit(fr[fi].got, sdone[i]); pi.pWaitSemaphores = &sdone[i]; r = vkQueuePresentKHR(queue, &pi); if (r != VK_SUCCESS) stale = 1;
}
#else
static void present(void)                                                    /* the picture in I_SCREEN to the screen itself; also ends the frame */
{
  VkImageBlit c = { .srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .srcOffsets = { { 0, 0, 0 }, { iw, ih, 1 } }, .dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .dstOffsets = { { 0, 0, 0 }, { sw, sh, 1 } } }; int i;
  VkTimelineSemaphoreSubmitInfo ti = { .sType = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO, .signalSemaphoreValueCount = 1, .pSignalSemaphoreValues = &ndrawn }; VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .pNext = &ti, .signalSemaphoreCount = 1, .pSignalSemaphores = &drawn };
  if (!onto || !nsimg || (i = screen_sheet(direct)) < 0) { submit(VK_NULL_HANDLE, VK_NULL_HANDLE); return; }
  sheet_under(i); vkCmdBlitImage(cb, img[I_SCREEN].i, VK_IMAGE_LAYOUT_GENERAL, sheet[i].i, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c, VK_FILTER_NEAREST); sheet_over(i);
  submit(VK_NULL_HANDLE, VK_NULL_HANDLE); drawn_at[i] = ++ndrawn; OK(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE)); screen_show(i, direct, 1);      /* this comes after everything before it */
}
#endif

/* south, north, west and east of where the map has roads; anywhere else the lights of a town are only scattered */
static const float *streets(void)
{
  static float b[4]; static int n = -1; int i; if (n == nlines) return b;
  b[0] = b[2] = 1e9; b[1] = b[3] = -1e9; for (n = nlines, i = 0; i < n; i++) if (lines[i].cls < 6) { b[0] = fmin(b[0], lines[i].la0); b[1] = fmax(b[1], lines[i].la1); b[2] = fmin(b[2], lines[i].lo0); b[3] = fmax(b[3], lines[i].lo1); }
  return b;
}
static double look_; static uint32_t looked_;                                /* how bright the last picture was, the average of log 2, and how many pixels say so */
#define DIM (-4.)                                                            /* as bright as it has to be on the screen before eyes open wider */
/* eyes get used to the dark: indoors by day, and a little in the shade of a wood, the picture gets brighter, by up to 32 times, in a second or two,
   and back in less. Nothing changes in the open, at night or from high up */
static double eyes(double expo, double day, int show_)
{
  static double open_, was; double t = now() * 1e-3, dt = clampd(t - was, 0, .1), want = looked_ < 1 ? open_ : clampd(DIM - look_ - log2(expo), 0, 5) * day * (1 - clampd(view.eyealt / 2000 - 1, 0, 1)); was = t;
  if (getenv("PW_STEPS")) fprintf(stderr, "eyes: %.2f stops, want %.2f\n", look_ + log2(expo), want);
  open_ += (want - open_) * (show_ ? 1 - exp(-dt / (want > open_ ? .8 : .3)) : 1); return exp2(open_);
}
/* w x h of window from rw x rh worked out. n: how many frames the eye has been still */
static void frame_(int w, int h, int rw, int rh, int n, double ms, int show_)
{
  GFrame g; double t = now(), s, at[5]; V3 e, q; waits = grew = 0;
  if (onto && (stale || !nsimg || sw != w || sh != h)) chain_new(w, h);
  if (!sized(w, h)) return;
  if (recording) { submit(VK_NULL_HANDLE, VK_NULL_HANDLE); wait_frame(fi); }
  fi ^= 1; begin(); set_now = fi; tick++; at[0] = now(); sweep(); at[1] = now();
  if (fr[fi].timed) { uint64_t v[2]; if (vkGetQueryPoolResults(dev, times, 2 * fi, 2, sizeof v, v, 8, VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) rt_ms = (v[1] - v[0]) * (double)ns_tick * 1e-6; { const uint32_t *c = (uint32_t *)fr[fi].holes.p; holes_ = c[0]; sea_ = c[1]; looked_ = c[2]; if (looked_) look_ = c[3] / 64. / looked_ - 20; } }
  view_set(rw, rh); if (n == 0 || pending) { find_ground(ms); at[2] = now(); find_woods(); } else at[2] = now(); at[3] = now(); find_objects(); find_buildings(); find_bridges(); find_all(); at[4] = now();
  memset(&g, 0, sizeof g); g.layers = MEM_AT(m_layers); g.patches = MEM_AT(m_patches); g.parts = MEM_AT(m_parts); g.ents = MEM_AT(m_ents); g.cells = m_cells.chunk ? MEM_AT(m_cells) : 0; g.blocks = m_blocks.chunk ? MEM_AT(m_blocks) : 0; g.text = MEM_AT(m_text); g.font = MEM_AT(m_font); g.blue = MEM_AT(m_blue); g.over = over.addr; g.trees = m_kinds.chunk ? MEM_AT(m_kinds) : 0; g.slabs = m_slabs.chunk ? MEM_AT(m_slabs) : 0; g.spans = m_spans.chunk ? MEM_AT(m_spans) : 0;
  g.grid_lat = grid_lat; g.grid_lon = grid_lon; g.grid_ky = m_per_lat(grid_lat); g.grid_kx = m_per_lon(grid_lat); f3(g.r, view.r); f3(g.u, view.u); f3(g.f, view.f); g.k[0] = view.fx; g.k[1] = view.fy; g.k[2] = view.cx; g.k[3] = view.cy; g.size[0] = rw; g.size[1] = rh; g.out[0] = w; g.out[1] = h;
  { int i = n ? n : frames % 32; g.jit[0] = i ? halton(i, 2) - .5 : 0; g.jit[1] = i ? halton(i, 3) - .5 : 0; }
  if (!last_eye.x->_mp_d) fix_init(&last_eye);
  if (history) { memcpy(g.pr, last_.r, 36); memcpy(g.pk, last_.k, 16); memcpy(g.psize, last_.size, 8); f3(g.deye, fix_sub(&view.eye, &last_eye)); } else { memcpy(g.pr, g.r, 36); memcpy(g.pk, g.k, 16); memcpy(g.psize, g.size, 8); }
  f3(g.sun, view.sun); q = vnorm(vcross(view.sun, fabs(view.sun.z) < .9 ? v3(0, 0, 1) : v3(1, 0, 0))); f3(g.sunu, q); f3(g.sunv, vcross(view.sun, q)); f3(g.up, enu_at(view.eyelat, view.eyelon).u); e = vnorm(v3(view.eyed.x, view.eyed.y, view.eyed.z * WGS_A / WGS_B)); f3(g.eyen, e);
  g.eyealt = view.eyealt; g.near = view.near; g.air = VAR(V_AIR); g.relief = VAR(V_RELIEF); g.bright = VAR(V_FULLBRIGHT) != 0; g.shadow = VAR(V_SHADOW) != 0; g.roads = VAR(V_ROADS) != 0; g.grid = VAR(V_GRID); g.wire = VAR(V_WIRE) != 0; g.still = history ? n : -1; g.swell = VAR(V_SWELL);
  g.sea = show_ && VAR(V_SEA) > 0 ? sea_time : -sea_time;
  g.frame = frames; g.n = history ? n : 0; g.mesh = M; memcpy(g.town, streets(), sizeof g.town);
  s = sin(view.sunel * RAD); { double d = clampd((view.sunel + 8) / 12, 0, 1); d = d * d * (3 - 2 * d); g.moon = 1 - d; g.expo = (2.7 + 3.0 * (1 - clampd((view.sunel + 4) / 14, 0, 1))) * (1 - (.42 + .16 * clampd(view.sunel / 30, 0, 1)) * clampd(log10(fmax(view.eyealt, 1) / 2e4) / 1.7, 0, 1)); g.expo *= eyes(g.expo, d, show_); (void)s; }
  memcpy(fr[fi].uni.p, &g, sizeof g); last_ = g; mpf_set(last_eye.x, view.eye.x); mpf_set(last_eye.y, view.eye.y); mpf_set(last_eye.z, view.eye.z); history = 1; frames++;
  if (getenv("PW_STEPS")) { fprintf(stderr, "cpu %.1f\n", now() - t); double q0 = now(); flush(); fprintf(stderr, "builds %.1f, %d patches\n", now() - q0, nshow); }
  send_over(); wall_(); vkCmdResetQueryPool(cb, times, 2 * fi, 2); vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, times, 2 * fi); vkCmdFillBuffer(cb, fr[fi].holes.b, 0, 64, 0); wall_();
  vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &fr[fi].set, 0, NULL);
  if (air_was != g.air) { air_was = g.air; step(P_LUTS, 256, 64, 0, 0); step(P_LUTS, 48, 32, 1, 0); step(P_LUTS, 128, 1, 3, 0); }
  if (!n) step(P_LUTS, 192, 128, 2, 0);
  step(P_TRACE, rw, rh, 0, 0); step(P_TIME, rw, rh, 0, 0); if (g.sea > 0 && g.n >= 96) step(P_MIX, rw, rh, 0, 0); else { step(P_SMOOTH, rw, rh, 1, 0); step(P_SMOOTH, rw, rh, 2, 1); step(P_SMOOTH, rw, rh, 4, 2); step(P_SMOOTH, rw, rh, 8, 1); step(P_MIX, rw, rh, 0, 2); }      /* DONE in world.comp */ step(P_HOLD, w, h, 0, 0); step(P_SHOW, w, h, 0, 0);
  vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, times, 2 * fi + 1); fr[fi].timed = 1; rt_cpu_ms = now() - t; s = now(); if (show_) present(); else submit(VK_NULL_HANDLE, VK_NULL_HANDLE);
  snprintf(rt_note, sizeof rt_note, "card before %.1f, tidying %.1f, ground %.1f, woods %.1f, things %.1f, orders %.1f, handing over %.1f; %d waits, %d more memory", at[0] - t, at[1] - at[0], at[2] - at[1], at[3] - at[2], at[4] - at[3], s - at[4], now() - s, waits, grew);
}

static const double SCALE[] = { 1, .85, .72, .6, .5, .42 };
int rt_lost(void) { return lost; }
/* how much longer a frame takes at one sharpness than at another; about a fifth of it does not depend on that */
double rt_less_cost(int from, int to) { double k = SCALE[to] / SCALE[from]; return .2 + .8 * k * k; }
int rt_frame(int w, int h, int less, double ms, int show_) { double k = SCALE[less < 0 ? 0 : less > 5 ? 5 : less]; if (!rt_on || lost) return 0; rt_scale = k; stills = 0; frame_(w, h, clampd(ceil(w * k), 16, w), clampd(ceil(h * k), 16, h), 0, ms, show_); return pending; }
int rt_still(int w, int h, int show_) { if (!rt_on || lost) return 0; rt_scale = 1; if (last_.size[0] != w || last_.size[1] != h || !history) stills = 0; frame_(w, h, w, h, stills, 20, show_); if (pending) stills = 0; else stills++; return stills; }
void rt_again(int w, int h)                                                  /* the same picture with other writing on it */
{
  if (!rt_on || lost || !history) return;
  if (onto && (stale || !nsimg || sw != w || sh != h)) chain_new(w, h);
  all_quiet(); begin(); send_over(); fr[fi].timed = 0; vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &fr[set_now].set, 0, NULL); step(P_SHOW, w, h, 0, 0); present();
}
void rt_read(uint32_t *out, int stride)                                      /* the last picture, back here */
{
  VkBufferImageCopy c = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { iw, ih, 1 } }; int x, y; const uint8_t *s;
  all_quiet(); if (back.size < (VkDeviceSize)iw * ih * 4) { buf_free(&back); if (!buf_new(&back, (VkDeviceSize)iw * ih * 4, TO_HERE)) return; }
  begin(); wall_(); vkCmdCopyImageToBuffer(cb, img[I_SCREEN].i, VK_IMAGE_LAYOUT_GENERAL, back.b, 1, &c); wall_(); all_quiet();
  for (s = (uint8_t *)back.p, y = 0; y < ih; y++) for (x = 0; x < iw; x++, s += 4) out[(size_t)y * stride + x] = s[0] << 16 | s[1] << 8 | s[2];
}
int rt_sea(void) { return VAR(V_SEA) > 0 && VAR(V_SWELL) > 0 && sea_ > 12; }     /* there are waves to be seen, so nothing ever stands still */
int rt_holes(void) { all_quiet(); return *(uint32_t *)fr[fi].holes.p; }

/* ------------------------------------------------------------------ what is under a pixel: a ray of our own, no waiting for the card */
static double hit_tri(V3 o, V3 d, const float *a, const float *b, const float *c)          /* how far along d, or 0 */
{
  V3 A = v3(a[0], a[1], a[2]), e1 = vsub(v3(b[0], b[1], b[2]), A), e2 = vsub(v3(c[0], c[1], c[2]), A), p = vcross(d, e2), s, q; double det = vdot(e1, p), u, v; if (det == 0) return 0;
  s = vsub(o, A); u = vdot(s, p) / det; if (u < -1e-7 || u > 1 + 1e-7) return 0; q = vcross(s, e1); v = vdot(d, q) / det; if (v < -1e-7 || u + v > 1 + 1e-7) return 0; u = vdot(e2, q) / det; return u > 0 ? u : 0;
}
static int hit_ball(V3 c, double r, V3 d, double most_) { double t = vdot(c, d), k = vdot(c, c) - t * t; return k < r * r && t > -r && t - r < most_; }
int rt_pick(double x, double y, int w, int h, Pick *p)
{
  double best = 1e12, t, px, py; int i, j, k, kind = 0, id = 0; V3 d; memset(p, 0, sizeof *p); if (!history) return 0;
  px = (x * view.w / w - view.cx) / view.fx; py = (y * view.h / h - view.cy) / view.fy; d = vnorm(vmad(vmad(view.f, view.r, px), view.u, -py));
  for (i = 0; i < nshow; i++) {
    const Patch *q = show[i]; V3 c = vsub(q->mid, view.eyed), o = vmul(c, -1); if (!hit_ball(c, q->rmax, d, best)) continue;
    for (k = 0; k < 16; k++) { const float *b = q->ball[k]; int u, v, x0 = (k & 3) * (M / 4), y0 = (k >> 2) * (M / 4); if (!hit_ball(vadd(c, v3(b[0], b[1], b[2])), b[3], d, best)) continue;
      for (v = y0; v < y0 + M / 4; v++) for (u = x0; u < x0 + M / 4; u++) { const float (*f)[3] = (const float (*)[3])q->v + v * (M + 1) + u; int odd = (u ^ v) & 1; const float *a = f[0], *b_ = f[1], *c_ = f[M + 1], *e = f[M + 2];
        t = odd ? hit_tri(o, d, a, b_, c_) : hit_tri(o, d, a, b_, e); if (!(t > 0)) t = odd ? hit_tri(o, d, b_, e, c_) : hit_tri(o, d, a, e, c_); if (t > view.near && t < best) { best = t; kind = 1; id = q->slot; } } }
  }
  if (kind) best *= 1 + 1.2 / view.fy;
  if (nblocks && VAR(V_BLOCKS)) {
    int stack[64], sp = 0; V3 o = view.eyed, inv = v3(1 / d.x, 1 / d.y, 1 / d.z); stack[sp++] = 0;
    while (sp) {
      const Node *q = &nodes[stack[--sp]]; double t0 = 0, t1 = best, a, b;
#define AX(m) a = (q->lo.m - o.m) * inv.m; b = (q->hi.m - o.m) * inv.m; if (a > b) { t = a; a = b; b = t; } if (a > t0) t0 = a; if (b < t1) t1 = b;
      AX(x) AX(y) AX(z) if (t0 > t1) continue;
      if (!q->n) { stack[sp++] = q->kid; stack[sp++] = (int)(q - nodes) + 1; continue; }
      for (k = 0; k < q->n; k++) {
        const Block *g = &blocks[block_order[q->kid + k]]; V3 c = vsub(view.eyed, g->at), O = v3(vdot(c, g->f.e), vdot(c, g->f.n), vdot(c, g->f.u)), D = v3(vdot(d, g->f.e), vdot(d, g->f.n), vdot(d, g->f.u)); int r; if (g->hide) continue;
#define TRY(a_, b_, c_) do { t = hit_tri(O, D, a_, b_, c_); if (t > view.near && t < best) { best = t; kind = 3; id = block_order[q->kid + k]; } } while (0)
        for (r = 0; r < g->nring; r++) for (j = g->ring[r]; j < g->ring[r + 1]; j++) { const float *u = g->pt + 2 * j, *v = g->pt + 2 * (j + 1 < g->ring[r + 1] ? j + 1 : g->ring[r]); float A_[3] = { u[0], u[1], 0 }, B_[3] = { v[0], v[1], 0 }, C_[3] = { v[0], v[1], g->h }, D_[3] = { u[0], u[1], g->h }; TRY(A_, B_, C_); TRY(A_, C_, D_); }
        for (j = 0; j < g->ntri; j++) { float T[3][3]; for (r = 0; r < 3; r++) { T[r][0] = g->pt[2 * g->tri[3*j+r]]; T[r][1] = g->pt[2 * g->tri[3*j+r] + 1]; T[r][2] = g->h; } TRY(T[0], T[1], T[2]); }
      }
    }
  }
  if (nslabs && VAR(V_ROADS)) {
    int stack[64], sp = 0; V3 o = view.eyed, inv = v3(1 / d.x, 1 / d.y, 1 / d.z); double most_ = fmin(best, UP * view.fy); stack[sp++] = 0;
    while (sp) {
      const Node *q = &slab_nodes[stack[--sp]]; double t0 = 0, t1 = most_, a, b; AX(x) AX(y) AX(z) if (t0 > t1) continue;
      if (!q->n) { stack[sp++] = q->kid; stack[sp++] = (int)(q - slab_nodes) + 1; continue; }
      for (k = 0; k < q->n; k++) {
        int l = slab_order[q->kid + k]; const Slab *g = &slabs[l]; const Bridge *B = &bridges[g->of]; V3 c = vsub(view.eyed, B->at), O = v3(vdot(c, B->f.e), vdot(c, B->f.n), vdot(c, B->f.u)), D = v3(vdot(d, B->f.e), vdot(d, B->f.n), vdot(d, B->f.u));
        for (j = 0; j < 12; j++) { const unsigned char *z = SIDE[j >> 1]; if (g->skip >> (j >> 1) & 1) continue; t = hit_tri(O, D, g->c[z[0]], g->c[z[j & 1 ? 2 : 1]], g->c[z[j & 1 ? 3 : 2]]); if (t > view.near && t < most_) { best = most_ = t; kind = 4; id = l; } }
      }
    }
  }
  for (i = 0; i < nents; i++) {
    const Ent *e = &ents[i]; const Mesh *s; V3 O, D; if (e->hide || !ent_mesh || (k = ent_mesh[i]) < 0 || !hit_ball(vadd(e->rel, e->mid), e->r, d, best)) continue;
    s = mesh[k]; O = v3(-vdot(e->rel, e->bx) / e->sc[0], -vdot(e->rel, e->by) / e->sc[1], -vdot(e->rel, e->bz) / e->sc[2]); D = v3(vdot(d, e->bx) / e->sc[0], vdot(d, e->by) / e->sc[1], vdot(d, e->bz) / e->sc[2]);
    if (!s->box[0]) boxes(mesh[k]);
    { double o[3] = { O.x, O.y, O.z }, inv[3] = { 1 / D.x, 1 / D.y, 1 / D.z }; int a, b, c;
      for (a = 0; a << 9 < s->ntri; a++) if (hit_box(s->box[2][a], o, inv, best)) for (b = 8 * a; b < 8 * a + 8 && b << 6 < s->ntri; b++) if (hit_box(s->box[1][b], o, inv, best)) for (c = 8 * b; c < 8 * b + 8 && c << 3 < s->ntri; c++) if (hit_box(s->box[0][c], o, inv, best))
        for (j = 8 * c; j < 8 * c + 8 && j < s->ntri; j++) { t = hit_tri(O, D, s->v[3 * j], s->v[3 * j + 1], s->v[3 * j + 2]); if (t > view.near && t < best) { best = t; kind = 2; id = i; } } }
  }
  if (!kind) return 0;
  if (kind == 1) best /= 1 + 1.2 / view.fy;
  p->kind = kind; p->i = id; p->dist = best; p->rel = vmul(d, best); geodetic(vadd(view.eyed, p->rel), &p->lat, &p->lon, &p->alt); return kind;
}
#endif
