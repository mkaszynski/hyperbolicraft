#include "render.hpp"

#define GL_GLEXT_PROTOTYPES
#include <SDL_opengl.h>
#include <SDL_ttf.h>
#include <fontconfig/fontconfig.h>
#include <png.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <deque>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace hc {
namespace {

constexpr int atlas_width = 576;
constexpr int atlas_height = 18;
constexpr int atlas_stride = 18;
constexpr int tile_pixels = 16;
constexpr int view_tiles = 6;
constexpr int tessellation = 4;
constexpr double fog_near = 3.1;
constexpr double fog_far = 6.0;
constexpr std::int64_t view_height = 15;
constexpr std::array<float, 3> sky{0.61F, 0.75F, 0.83F};

struct Rect {
    int x{}, y{}, w{}, h{};
    bool contains(int px, int py) const {
        return px >= x && py >= y && px < x+w && py < y+h;
    }
};

struct Layout {
    Rect panel{};
    std::array<Rect, 36> storage{};
    std::array<Rect, 9> crafting{};
    Rect output{};
};

Layout layout(int width, int height, Station station) {
    Layout result;
    constexpr int size = 44;
    constexpr int stride = 49;
    result.panel = {(width-505)/2, (height-446)/2, 505, 446};
    const auto panel = result.panel;
    for (int i = 0; i < 36; ++i) {
        const auto row = i < 9 ? 3 : (i-9)/9;
        const auto column = i%9;
        result.storage[i] = {panel.x+34+column*stride, panel.y+214+row*stride+(row == 3 ? 8 : 0), size, size};
    }
    const int rows = station == Station::table ? 3 : (station == Station::hand ? 2 : 1);
    const int columns = station == Station::table ? 3 : 2;
    for (int row = 0; row < rows; ++row) {
        for (int col = 0; col < columns; ++col) {
            result.crafting[row*3+col] = {panel.x+35+col*43, panel.y+54+row*43, 38, 38};
        }
    }
    result.output = {panel.x+231, panel.y+74, size, size};
    return result;
}

struct Vert {
    float time, x, z, height;
    float u, v;
    float red, green, blue, alpha;
};

struct Mesh {
    Frame anchor;
    std::int64_t level{};
    std::uint64_t revision{};
    std::vector<NearbyTile> columns;
    std::vector<Vert> solid;
    std::vector<Vert> water;
    std::size_t next_column{};
};

struct Batch {
    GLuint buffer{};
    GLsizei solids{};
    GLsizei water{};
    Mesh mesh;
};

Matrix orientation(const Frame& from, const Frame& to) {
    Matrix result{{{1, 0, 0}, {0, 0, 0}, {0, 0, 0}}};
    const std::array from_axes{from.x, from.z};
    const std::array to_axes{to.x, to.z};
    for (int col = 0; col < 2; ++col) {
        Tile opposite;
        for (int i = 0; i < 3; ++i) opposite[i] = Quad{} - from_axes[col][i];
        for (int row = 0; row < 2; ++row) {
            if (from_axes[col] == to_axes[row]) result[row+1][col+1] = 1;
            if (opposite == to_axes[row]) result[row+1][col+1] = -1;
        }
    }
    return result;
}

const NearbyTile* find_tile(const Mesh& mesh, const Frame& tile) {
    const auto found = std::ranges::find_if(mesh.columns, [&](const auto& column) {
        return column.frame.center == tile.center;
    });
    return found == mesh.columns.end() ? nullptr : &*found;
}

std::array<float, 2> tex_coords(Material material, double u, double v) {
    const auto tile = static_cast<unsigned>(material);
    return {static_cast<float>((tile*atlas_stride+1.001 + 15.998*u)/atlas_width),
        static_cast<float>((1.001 + 15.998*v)/atlas_height)};
}

Vert vertex(const Vec& point, double height, Material material, double u, double v,
    float shade, float alpha = 1) {
    const auto tex = tex_coords(material, u, v);
    return {static_cast<float>(point[0]), static_cast<float>(point[1]), static_cast<float>(point[2]),
        static_cast<float>(height), tex[0], tex[1], shade, shade, shade, alpha};
}

void append_quad(std::vector<Vert>& out, const std::array<Vert, 4>& rect) {
    constexpr std::array order{0, 1, 2, 0, 2, 3};
    for (int index : order) out.push_back(rect[index]);
}

void surface(std::vector<Vert>& output, const std::array<Vec, 25>& horizontal,
    int face, double y, Material material, float light, float alpha = 1) {
    const auto point = [&](int x, int z) -> const Vec& { return horizontal[z*5+x]; };
    constexpr double step = 1.0/tessellation;
    const int count = face < 4 ? 1 : tessellation;
    const bool water = material == Material::water;
    const double top = water ? 0.84 : 1.0;
    for (int j = 0; j < count; ++j) {
        for (int i = 0; i < tessellation; ++i) {
            const double u = i*step;
            const double v = j*step;
            if (face < 4) {
                const auto& a = face < 2 ? point(face == 0 ? 4 : 0, i)
                    : point(i, face == 2 ? 4 : 0);
                const auto& b = face < 2 ? point(face == 0 ? 4 : 0, i+1)
                    : point(i+1, face == 2 ? 4 : 0);
                append_quad(output, {{vertex(a, y, material, u, 1, light, alpha),
                    vertex(b, y, material, u+step, 1, light, alpha),
                    vertex(b, y+top, material, u+step, 0, light, alpha),
                    vertex(a, y+top, material, u, 0, light, alpha)}});
            } else {
                const double h = y + (face == 4 ? top : 0);
                append_quad(output, {{vertex(point(i, j), h, material, u, v, light, alpha),
                    vertex(point(i+1, j), h, material, u+step, v, light, alpha),
                    vertex(point(i+1, j+1), h, material, u+step, v+step, light, alpha),
                    vertex(point(i, j+1), h, material, u, v+step, light, alpha)}});
            }
        }
    }
}

std::array<Vec, 25> grid(const Matrix& tile) {
    std::array<Vec, 25> points{};
    for (int z = 0; z <= tessellation; ++z) {
        for (int x = 0; x <= tessellation; ++x) {
            points[z*5+x] = transform_point(tile, square_point(
                static_cast<double>(x)/tessellation, static_cast<double>(z)/tessellation));
        }
    }
    return points;
}

bool occludes(Material material) {
    return solid(material) && material != Material::leaves;
}

void build_column(World& world, Mesh& mesh, const NearbyTile& column) {
    const double distance = std::acosh(std::max(1.0, column.local[0][0]))/edge_length;
    if (distance > fog_far + 1) return;
    const auto points = grid(column.local);
    std::array<Frame, 4> neighbors{};
    for (int face = 0; face < 4; ++face) neighbors[face] = column.frame.across(face);
    Material below = world.get(column.frame, mesh.level-view_height-1);
    Material current = world.get(column.frame, mesh.level-view_height);
    for (auto y = mesh.level-view_height; y <= mesh.level+view_height; ++y) {
        const auto above = world.get(column.frame, y+1);
        if (current == Material::torch) {
            const auto h = static_cast<double>(y-mesh.level);
            for (int axis = 0; axis < 2; ++axis) {
                const auto a = transform_point(column.local, square_point(axis ? .5 : .25, axis ? .25 : .5));
                const auto b = transform_point(column.local, square_point(axis ? .5 : .75, axis ? .75 : .5));
                append_quad(mesh.solid, {{vertex(a, h, current, 0, 1, 1), vertex(b, h, current, 1, 1, 1),
                    vertex(b, h+.78, current, 1, 0, 1), vertex(a, h+.78, current, 0, 0, 1)}});
            }
        } else if (current != Material::air) {
            const bool water = current == Material::water;
            auto& vertices = water ? mesh.water : mesh.solid;
            const auto visible = [&](Material adjoining) {
                return adjoining != current && !occludes(adjoining);
            };
            const auto h = static_cast<double>(y-mesh.level);
            const float variation = 0.93F + 0.07F*static_cast<float>(
                BlockHash{}({column.frame.center, y}) % 71)/70;
            const float alpha = water ? 0.77F : 1.0F;
            for (int face = 0; face < 4; ++face) {
                if (visible(world.get(neighbors[face], y))) {
                    surface(vertices, points, face, h, current, variation*0.78F, alpha);
                }
            }
            if (visible(above)) surface(vertices, points, 4, h, current, variation, alpha);
            if (!water && visible(below)) {
                surface(vertices, points, 5, h, current, variation*0.56F, alpha);
            }
        }
        below = current;
        current = above;
    }
}

GLuint upload_texture(int width, int height, const void* pixels, bool linear) {
    GLuint texture;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    return texture;
}

GLuint load_atlas(const std::filesystem::path& folder) {
    std::vector<std::uint8_t> pixels(atlas_width*atlas_height*4, 255);
    for (unsigned i = 1; i < static_cast<unsigned>(Material::count); ++i) {
        const auto path = folder/(std::string(texture_name(static_cast<Material>(i))) + ".png");
        png_image image{};
        image.version = PNG_IMAGE_VERSION;
        if (!png_image_begin_read_from_file(&image, path.c_str()) || image.width != tile_pixels
            || image.height != tile_pixels) {
            png_image_free(&image);
            throw std::runtime_error("Cannot open 16x16 block texture " + path.string());
        }
        std::array<std::uint8_t, tile_pixels*tile_pixels*4> decoded{};
        image.format = PNG_FORMAT_RGBA;
        if (!png_image_finish_read(&image, nullptr, decoded.data(), 0, nullptr)) {
            png_image_free(&image);
            throw std::runtime_error("Cannot decode texture " + path.string());
        }
        png_image_free(&image);
        for (int y = 0; y < atlas_stride; ++y) {
            for (int x = 0; x < atlas_stride; ++x) {
                const auto source = (std::clamp(y-1, 0, 15)*16+std::clamp(x-1, 0, 15))*4;
                const auto destination = (y*atlas_width+i*atlas_stride+x)*4;
                std::copy_n(decoded.begin()+source, 4, pixels.begin()+destination);
            }
        }
    }
    return upload_texture(atlas_width, atlas_height, pixels.data(), false);
}

GLuint compile_shader(GLenum type, const char* source) {
    const auto shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint good;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &good);
    if (good) return shader;
    std::array<char, 2048> log{};
    glGetShaderInfoLog(shader, static_cast<GLsizei>(log.size()), nullptr, log.data());
    glDeleteShader(shader);
    throw std::runtime_error("OpenGL shader failed: " + std::string(log.data()));
}

GLuint world_program() {
    constexpr const char* vertex_source = R"shader(#version 120
uniform mat3 observer;
uniform float eye;
uniform float edge;
varying vec2 uv;
varying vec4 tint;
varying vec3 radial;
void main() {
    vec3 position = observer * gl_Vertex.xyz;
    vec3 view = vec3(position.y / edge, gl_Vertex.w - eye, -position.z / edge);
    gl_Position = gl_ModelViewProjectionMatrix * vec4(view, 1.0);
    uv = gl_MultiTexCoord0.xy;
    tint = gl_Color;
    radial = vec3(position.yz, view.y);
}
)shader";
    constexpr const char* fragment_source = R"shader(#version 120
uniform sampler2D atlas;
uniform float edge;
uniform vec2 fog_range;
uniform vec3 fog_color;
varying vec2 uv;
varying vec4 tint;
varying vec3 radial;
void main() {
    vec4 color = texture2D(atlas, uv) * tint;
    if (color.a < 0.16) discard;
    float h = length(radial.xy);
    float distance = length(vec2(log(h + sqrt(h*h + 1.0)) / edge, radial.z * 0.40));
    float fog = smoothstep(fog_range.x, fog_range.y, distance);
    gl_FragColor = vec4(mix(color.rgb, fog_color, fog), mix(color.a, 1.0, fog));
}
)shader";
    const auto vertex_shader = compile_shader(GL_VERTEX_SHADER, vertex_source);
    const auto fragment_shader = compile_shader(GL_FRAGMENT_SHADER, fragment_source);
    const auto program = glCreateProgram();
    glAttachShader(program, vertex_shader);
    glAttachShader(program, fragment_shader);
    glLinkProgram(program);
    glDeleteShader(vertex_shader);
    glDeleteShader(fragment_shader);
    GLint good;
    glGetProgramiv(program, GL_LINK_STATUS, &good);
    if (!good) {
        glDeleteProgram(program);
        throw std::runtime_error("Cannot link the OpenGL world renderer");
    }
    return program;
}

void textured_rect(Rect rect, float min_u, float min_v, float max_u, float max_v) {
    glBegin(GL_QUADS);
    glTexCoord2f(min_u, min_v); glVertex2i(rect.x, rect.y);
    glTexCoord2f(max_u, min_v); glVertex2i(rect.x+rect.w, rect.y);
    glTexCoord2f(max_u, max_v); glVertex2i(rect.x+rect.w, rect.y+rect.h);
    glTexCoord2f(min_u, max_v); glVertex2i(rect.x, rect.y+rect.h);
    glEnd();
}

void fill(Rect rect, float r, float g, float b, float a = 1) {
    glDisable(GL_TEXTURE_2D);
    glColor4f(r, g, b, a);
    textured_rect(rect, 0, 0, 0, 0);
}

TTF_Font* open_font(int size) {
    if (const auto* path = std::getenv("HYPERBOLICRAFT_FONT"); path && *path) {
        if (auto* font = TTF_OpenFont(path, size)) return font;
        throw std::runtime_error("Cannot open HYPERBOLICRAFT_FONT: " + std::string(TTF_GetError()));
    }
    using Pattern = std::unique_ptr<FcPattern, decltype(&FcPatternDestroy)>;
    const Pattern requested(FcNameParse(reinterpret_cast<const FcChar8*>("DejaVu Sans")), FcPatternDestroy);
    if (requested && FcConfigSubstitute(nullptr, requested.get(), FcMatchPattern)) {
        FcDefaultSubstitute(requested.get());
        FcResult result{};
        const Pattern matched(FcFontMatch(nullptr, requested.get(), &result), FcPatternDestroy);
        FcChar8* file{};
        int index{};
        if (matched && FcPatternGetString(matched.get(), FC_FILE, 0, &file) == FcResultMatch) {
            FcPatternGetInteger(matched.get(), FC_INDEX, 0, &index);
            if (auto* font = TTF_OpenFontIndex(reinterpret_cast<const char*>(file), size, index)) return font;
        }
    }
    throw std::runtime_error("No usable desktop font was found. Install DejaVu Sans or set HYPERBOLICRAFT_FONT.");
}

}  // namespace

struct Renderer::Data {
    struct Text {
        GLuint texture{};
        int width{}, height{};
    };

    SDL_Window* window;
    TTF_Font* small{};
    TTF_Font* large{};
    GLuint atlas{};
    GLuint program{};
    Batch ready;
    std::optional<Mesh> pending;
    std::unordered_map<std::string, Text> labels;
    std::deque<std::string> label_order;
    int width{}, height{};

    explicit Data(SDL_Window* sdl, const std::filesystem::path& assets) : window(sdl) {
        try {
            atlas = load_atlas(assets);
            program = world_program();
            glGenBuffers(1, &ready.buffer);
            small = open_font(15);
            large = open_font(25);
        } catch (...) {
            release();
            throw;
        }
    }

    ~Data() { release(); }

    void release() {
        for (const auto& [key, value] : labels) glDeleteTextures(1, &value.texture);
        if (small) TTF_CloseFont(small);
        if (large) TTF_CloseFont(large);
        if (ready.buffer) glDeleteBuffers(1, &ready.buffer);
        if (atlas) glDeleteTextures(1, &atlas);
        if (program) glDeleteProgram(program);
    }

    void submit(Mesh mesh) {
        glBindBuffer(GL_ARRAY_BUFFER, ready.buffer);
        ready.solids = static_cast<GLsizei>(mesh.solid.size());
        ready.water = static_cast<GLsizei>(mesh.water.size());
        mesh.solid.insert(mesh.solid.end(), mesh.water.begin(), mesh.water.end());
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(mesh.solid.size()*sizeof(Vert)),
            mesh.solid.data(), GL_STATIC_DRAW);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        std::vector<Vert>().swap(mesh.solid);
        std::vector<Vert>().swap(mesh.water);
        ready.mesh = std::move(mesh);
    }

    void stream(Game& game) {
        const auto matches = [&](const Mesh& mesh, int allowed_steps) {
            const auto* tile = find_tile(mesh, game.player.tile);
            return tile && tile->steps <= allowed_steps && std::abs(game.player.feet.layer-mesh.level) <= 4
                && mesh.revision == game.world.revision();
        };
        if (matches(ready.mesh, 1) && !pending) return;
        if (!pending || !matches(*pending, 2)) {
            pending = Mesh{};
            pending->anchor = game.player.tile;
            pending->level = game.player.feet.layer;
            pending->revision = game.world.revision();
            pending->columns = neighborhood(pending->anchor, view_tiles);
        }
        const auto* current = find_tile(ready.mesh, game.player.tile);
        const auto budget = std::chrono::steady_clock::now()
            + std::chrono::milliseconds(!current || current->steps > 3 ? 6 : 4);
        do {
            const auto& column = pending->columns[pending->next_column++];
            build_column(game.world, *pending, column);
        } while (pending->next_column < pending->columns.size()
            && (ready.mesh.columns.empty() || std::chrono::steady_clock::now() < budget));
        if (pending->next_column == pending->columns.size()) {
            submit(std::move(*pending));
            pending.reset();
        }
    }

    void text(std::string_view label, int x, int y, bool big = false, bool centered = false) {
        if (label.empty()) return;
        auto key = std::string(big ? "B" : "S") + std::string(label);
        auto found = labels.find(key);
        if (found == labels.end()) {
            const std::string input(label);
            auto* raw = TTF_RenderUTF8_Blended(big ? large : small, input.c_str(), SDL_Color{245, 248, 244, 255});
            if (!raw) return;
            auto* surface = SDL_ConvertSurfaceFormat(raw, SDL_PIXELFORMAT_RGBA32, 0);
            SDL_FreeSurface(raw);
            if (!surface) return;
            const Text value{upload_texture(surface->w, surface->h, surface->pixels, true),
                surface->w, surface->h};
            SDL_FreeSurface(surface);
            if (labels.size() >= 180) {
                const auto oldest = labels.find(label_order.front());
                glDeleteTextures(1, &oldest->second.texture);
                labels.erase(oldest);
                label_order.pop_front();
            }
            label_order.push_back(key);
            found = labels.emplace(std::move(key), value).first;
        }
        const auto& value = found->second;
        glEnable(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, value.texture);
        glColor4f(1, 1, 1, 1);
        textured_rect({centered ? x-value.width/2 : x, y, value.width, value.height}, 0, 0, 1, 1);
    }

    void icon(Stack stack, Rect rect) {
        if (!stack.count) return;
        const auto lo = tex_coords(stack.item, 0, 0);
        const auto hi = tex_coords(stack.item, 1, 1);
        const int size = std::min(rect.w, rect.h)-8;
        glEnable(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, atlas);
        glColor4f(1, 1, 1, 1);
        textured_rect({rect.x+(rect.w-size)/2, rect.y+(rect.h-size)/2, size, size}, lo[0], lo[1], hi[0], hi[1]);
        if (stack.count > 1) text(std::to_string(stack.count), rect.x+rect.w-19, rect.y+rect.h-18);
        if (const int limit = durability(stack.item); limit && stack.wear) {
            const int remaining = (rect.w-8)*(limit-stack.wear)/limit;
            fill({rect.x+4, rect.y+rect.h-4, rect.w-8, 2}, .34F, .31F, .28F);
            fill({rect.x+4, rect.y+rect.h-4, remaining, 2}, .53F, .72F, .30F);
        }
    }

    void slot(Rect r, Stack stack, bool selected = false) {
        fill(r, selected ? .78F : .28F, selected ? .82F : .32F, selected ? .64F : .31F, .97F);
        fill({r.x+2, r.y+2, r.w-4, r.h-4}, .13F, .17F, .16F, .96F);
        icon(stack, r);
    }

    void world(Game& game, const std::optional<Hit>& hit) {
        stream(game);
        const auto* tile = find_tile(ready.mesh, game.player.tile);
        if (!tile) return;
        const auto tile_to_anchor = compose(tile->local, orientation(game.player.tile, tile->frame));
        const auto observer = inverse(compose(tile_to_anchor, game.player.view));
        std::array<float, 9> uniform{};
        for (int i = 0; i < 3; ++i) {
            for (int j = 0; j < 3; ++j) uniform[i+3*j] = static_cast<float>(observer[i][j]);
        }
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LEQUAL);
        glDisable(GL_BLEND);
        glMatrixMode(GL_PROJECTION);
        glLoadIdentity();
        constexpr double near = .035;
        constexpr double far = 11000.0;
        const double half = near*std::tan(32.5*std::numbers::pi/180.0);
        glFrustum(-half*width/height, half*width/height, -half, half, near, far);
        glMatrixMode(GL_MODELVIEW);
        glLoadIdentity();
        glRotated(-game.player.pitch*180.0/std::numbers::pi, 1, 0, 0);

        glUseProgram(program);
        glUniformMatrix3fv(glGetUniformLocation(program, "observer"), 1, GL_FALSE, uniform.data());
        glUniform1f(glGetUniformLocation(program, "eye"), static_cast<float>(
            game.player.feet.relative_to(ready.mesh.level)+eye_height));
        glUniform1f(glGetUniformLocation(program, "edge"), static_cast<float>(edge_length));
        glUniform2f(glGetUniformLocation(program, "fog_range"), fog_near, fog_far);
        glUniform3fv(glGetUniformLocation(program, "fog_color"), 1, sky.data());
        glUniform1i(glGetUniformLocation(program, "atlas"), 0);
        glBindTexture(GL_TEXTURE_2D, atlas);
        glBindBuffer(GL_ARRAY_BUFFER, ready.buffer);
        glEnableClientState(GL_VERTEX_ARRAY);
        glEnableClientState(GL_TEXTURE_COORD_ARRAY);
        glEnableClientState(GL_COLOR_ARRAY);
        glVertexPointer(4, GL_FLOAT, sizeof(Vert), nullptr);
        glTexCoordPointer(2, GL_FLOAT, sizeof(Vert), reinterpret_cast<const void*>(offsetof(Vert, u)));
        glColorPointer(4, GL_FLOAT, sizeof(Vert), reinterpret_cast<const void*>(offsetof(Vert, red)));
        glDrawArrays(GL_TRIANGLES, 0, ready.solids);
        if (ready.water) {
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            glDepthMask(GL_FALSE);
            glDrawArrays(GL_TRIANGLES, ready.solids, ready.water);
            glDepthMask(GL_TRUE);
            glDisable(GL_BLEND);
        }
        glDisableClientState(GL_VERTEX_ARRAY);
        glDisableClientState(GL_TEXTURE_COORD_ARRAY);
        glDisableClientState(GL_COLOR_ARRAY);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glUseProgram(0);
        glDisable(GL_TEXTURE_2D);

        if (hit && !game.inventory_open) {
            if (const auto* selected = find_tile(ready.mesh, hit->tile)) {
                const bool water = hit->material == Material::water;
                const double lower = static_cast<double>(hit->layer-ready.mesh.level)
                    - game.player.feet.relative_to(ready.mesh.level)-eye_height;
                const double upper = lower+(water ? .84 : 1);
                const auto model = compose(observer, selected->local);
                constexpr std::array endpoints{std::array{0.0, 0.0}, std::array{1.0, 0.0},
                    std::array{1.0, 1.0}, std::array{0.0, 1.0}};
                const auto point = [&](double u, double v, double y) {
                    const auto p = transform_point(model, square_point(u, v));
                    glVertex3d(p[1]/edge_length, y, -p[2]/edge_length);
                };
                glEnable(GL_POLYGON_OFFSET_LINE);
                glPolygonOffset(-2, -2);
                glColor3f(.23F, .28F, .19F);
                glLineWidth(1.5F);
                glBegin(GL_LINES);
                for (int i = 0; i < 4; ++i) {
                    const auto [u, v] = endpoints[i];
                    const auto [x, z] = endpoints[(i+1)%4];
                    point(u, v, lower); point(u, v, upper);
                    for (int k = 0; k < tessellation; ++k) {
                        const double a = static_cast<double>(k)/tessellation;
                        const double b = static_cast<double>(k+1)/tessellation;
                        point(std::lerp(u, x, a), std::lerp(v, z, a), lower);
                        point(std::lerp(u, x, b), std::lerp(v, z, b), lower);
                        point(std::lerp(u, x, a), std::lerp(v, z, a), upper);
                        point(std::lerp(u, x, b), std::lerp(v, z, b), upper);
                    }
                }
                glEnd();
                glLineWidth(1);
                glDisable(GL_POLYGON_OFFSET_LINE);
            }
        }
    }

    void hud(const Game& game, const std::optional<Hit>& target, const InputView& input) {
        glDisable(GL_DEPTH_TEST);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glMatrixMode(GL_PROJECTION);
        glLoadIdentity();
        glOrtho(0, width, height, 0, -1, 1);
        glMatrixMode(GL_MODELVIEW);
        glLoadIdentity();

        if (!game.inventory_open) {
            const int box = 47;
            const int gap = 3;
            const int start = (width-(box+gap)*9+gap)/2;
            for (int i = 0; i < 9; ++i) {
                const Rect cell{start+i*(box+gap), height-64, box, box};
                slot(cell, game.inventory.slots[i], i == game.inventory.selected);
                text(std::to_string(i+1), cell.x+4, cell.y+2);
            }
            if (game.inventory.held().count) {
                text(material_name(game.inventory.held().item), width/2, height-88, false, true);
            }
            const int mid_x = width/2;
            const int mid_y = height/2;
            if (!input.paused) {
                fill({mid_x-7, mid_y-1, 15, 3}, .13F, .17F, .16F, .85F);
                fill({mid_x-1, mid_y-7, 3, 15}, .13F, .17F, .16F, .85F);
                fill({mid_x-5, mid_y, 11, 1}, 1, 1, 1, .95F);
                fill({mid_x, mid_y-5, 1, 11}, 1, 1, 1, .95F);
                if (input.mining > 0) {
                    fill({mid_x-22, mid_y+17, 44, 4}, .14F, .18F, .16F, .94F);
                    fill({mid_x-21, mid_y+18, static_cast<int>(42*input.mining), 2}, .79F, .88F, .55F);
                }
            }
            if (input.show_help) {
                fill({19, 19, 332, 77}, .10F, .17F, .15F, .86F);
                text("Hyperbolicraft", 30, 23, true);
                text("WASD  Move   ·   Space  Jump   ·   T  Craft", 31, 53);
                text("Hold left  Mine   ·   Right  Place or use", 31, 72);
            }
            if (input.diagnostics) {
                const std::string details = "Y " + std::to_string(game.player.feet.layer)
                    + "    Chunks " + std::to_string(game.world.resident_chunks())
                    + "    FPS " + std::to_string(static_cast<unsigned>(input.fps));
                fill({19, input.show_help ? 101 : 19, 284, 28}, .10F, .17F, .15F, .84F);
                text(details, 29, input.show_help ? 106 : 24);
            }
            if (target && input.show_help) text(material_name(target->material), mid_x, mid_y+28, false, true);
            if (input.paused) {
                fill({0, 0, width, height}, .10F, .16F, .13F, .68F);
                text("Paused", mid_x, mid_y-48, true, true);
                text("Esc  Resume     Q  Save and quit", mid_x, mid_y, false, true);
            }
            return;
        }

        fill({0, 0, width, height}, .12F, .16F, .14F, .63F);
        const auto controls = layout(width, height, game.inventory.station);
        const auto panel = controls.panel;
        fill(panel, .11F, .17F, .15F, .98F);
        const auto station = game.inventory.station;
        text(station == Station::furnace ? "Furnace" : (station == Station::table ? "Crafting table" : "Hand crafting"),
            panel.x+34, panel.y+15, true);
        for (std::size_t i = 0; i < controls.crafting.size(); ++i) {
            const auto r = controls.crafting[i];
            if (r.w) slot(r, game.inventory.grid[i], r.contains(input.mouse_x, input.mouse_y));
        }
        text("→", panel.x+201, panel.y+83, true);
        slot(controls.output, game.inventory.result(), controls.output.contains(input.mouse_x, input.mouse_y));
        text(station == Station::furnace ? "Ore then coal" : "Left click  Move",
            panel.x+300, panel.y+70);
        text("Right click  Split", panel.x+300, panel.y+94);
        text("T  Return to world", panel.x+300, panel.y+118);
        text("Inventory", panel.x+35, panel.y+190);
        Stack hovered{};
        for (std::size_t i = 0; i < controls.storage.size(); ++i) {
            const auto r = controls.storage[i];
            const bool is_hovered = r.contains(input.mouse_x, input.mouse_y);
            slot(r, game.inventory.slots[i], is_hovered || static_cast<int>(i) == game.inventory.selected);
            if (is_hovered) hovered = game.inventory.slots[i];
        }
        for (std::size_t i = 0; i < controls.crafting.size(); ++i) {
            if (controls.crafting[i].contains(input.mouse_x, input.mouse_y)) hovered = game.inventory.grid[i];
        }
        if (controls.output.contains(input.mouse_x, input.mouse_y)) hovered = game.inventory.result();
        if (hovered.count) text(material_name(hovered.item), panel.x+34, panel.y+421);
        icon(game.inventory.cursor, {input.mouse_x-18, input.mouse_y-18, 36, 36});
    }
};

Renderer::Renderer(SDL_Window* w, const std::filesystem::path& assets)
    : data_(std::make_unique<Data>(w, assets)) {}

Renderer::~Renderer() = default;

void Renderer::draw(Game& game, const std::optional<Hit>& target, const InputView& input) {
    auto& renderer = *data_;
    SDL_GL_GetDrawableSize(renderer.window, &renderer.width, &renderer.height);
    if (!renderer.width || !renderer.height) return;
    glViewport(0, 0, renderer.width, renderer.height);
    glClearColor(sky[0], sky[1], sky[2], 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    renderer.world(game, target);
    renderer.hud(game, target, input);
}

SlotHit Renderer::slot_at(const Inventory& inventory, int x, int y) const {
    const auto controls = layout(data_->width, data_->height, inventory.station);
    for (std::size_t i = 0; i < controls.storage.size(); ++i) {
        if (controls.storage[i].contains(x, y)) return {SlotKind::storage, static_cast<int>(i)};
    }
    for (std::size_t i = 0; i < controls.crafting.size(); ++i) {
        if (controls.crafting[i].contains(x, y)) return {SlotKind::crafting, static_cast<int>(i)};
    }
    if (controls.output.contains(x, y)) return {SlotKind::output, 0};
    return {};
}

void Renderer::screenshot(const std::filesystem::path& path) const {
    const auto& render = *data_;
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(render.width)*render.height*4);
    glReadPixels(0, 0, render.width, render.height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    png_image image{};
    image.version = PNG_IMAGE_VERSION;
    image.width = static_cast<png_uint_32>(render.width);
    image.height = static_cast<png_uint_32>(render.height);
    image.format = PNG_FORMAT_RGBA;
    if (!png_image_write_to_file(&image, path.c_str(), 0, pixels.data(), -render.width*4, nullptr)) {
        throw std::runtime_error("Cannot write screenshot " + path.string());
    }
}

bool Renderer::center_has_sky() const {
    const int width = data_->width/3;
    const int height = data_->height/3;
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(width)*height*4);
    glReadPixels((data_->width-width)/2, (data_->height-height)/2,
        width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    for (std::size_t i = 0; i < pixels.size(); i += 4) {
        if (std::abs(pixels[i]-255*sky[0]) < 1.1F
            && std::abs(pixels[i+1]-255*sky[1]) < 1.1F
            && std::abs(pixels[i+2]-255*sky[2]) < 1.1F) return true;
    }
    return false;
}

}  // namespace hc
