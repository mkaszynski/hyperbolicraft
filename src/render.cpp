#include "render.hpp"
#include "render_distance.hpp"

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
#include <future>
#include <limits>
#include <list>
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
constexpr int initial_view_steps = 5;
constexpr int maximum_view_steps = 10;
constexpr int mesh_columns_per_frame = 96;
constexpr std::size_t mesh_cache_limit = 6500;
constexpr std::size_t mesh_byte_limit = 64 * 1024 * 1024;
constexpr int tessellation = 4;
constexpr int wall_height_segments = 2;
constexpr double starting_fog = 3.2;
constexpr double maximum_fog = 7.4;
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

struct View {
    Frame anchor;
    std::int64_t level{};
    std::vector<NearbyTile> tracking;
    std::vector<std::optional<Frame>> addresses;
    std::unordered_map<Tile, std::size_t, TileHash> indices;
};

struct Candidate {
    std::size_t index{};
    std::int64_t level{};
    double time{};
};

struct ColumnGeometry {
    std::vector<Vert> solid;
    std::vector<Vert> water;
};

using MeshOrder = std::list<Block>;

struct Batch {
    Frame frame;
    std::array<Tile, 4> neighbors;
    GLuint buffer{};
    GLsizei solids{};
    GLsizei water{};
    float min_height{}, max_height{};
    std::size_t bytes{};
    MeshOrder::iterator age;
};

Vec center(const Matrix& matrix) {
    return {matrix[0][0], matrix[1][0], matrix[2][0]};
}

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

const NearbyTile* find_tile(const View& view, const Frame& tile) {
    const auto found = std::ranges::find_if(view.tracking, [&](const auto& column) {
        return column.frame.center == tile.center;
    });
    return found == view.tracking.end() ? nullptr : &*found;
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
    const int count = face < 4 ? wall_height_segments : tessellation;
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
                const double low = static_cast<double>(j)/wall_height_segments;
                const double high = static_cast<double>(j+1)/wall_height_segments;
                append_quad(output, {{vertex(a, y+top*low, material, u, 1-low, light, alpha),
                    vertex(b, y+top*low, material, u+step, 1-low, light, alpha),
                    vertex(b, y+top*high, material, u+step, 1-high, light, alpha),
                    vertex(a, y+top*high, material, u, 1-high, light, alpha)}});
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

ColumnGeometry build_column(World& world, const Frame& frame, const std::array<Frame, 4>& neighbors,
    std::int64_t level) {
    static const auto points = grid(identity);
    constexpr auto height = 2*view_height+3;
    const auto first = level-view_height-1;
    std::array<Material, height> column{};
    world.read_column(frame, first, column);
    if (std::ranges::all_of(column, [](Material material) { return material == Material::air; })) return {};

    std::array<std::array<Material, height>, 4> adjoining{};
    for (int side = 0; side < 4; ++side) world.read_column(neighbors[side], first, adjoining[side]);
    const auto key = TileHash{}(frame.center);
    ColumnGeometry mesh;
    for (std::size_t layer = 1; layer < column.size()-1; ++layer) {
        const auto current = column[layer];
        if (current == Material::air) continue;
        const auto y = first+static_cast<std::int64_t>(layer);
        const auto h = static_cast<double>(y-level);
        if (current == Material::torch) {
            for (int axis = 0; axis < 2; ++axis) {
                const auto a = square_point(axis ? .5 : .25, axis ? .25 : .5);
                const auto b = square_point(axis ? .5 : .75, axis ? .75 : .5);
                append_quad(mesh.solid, {{vertex(a, h, current, 0, 1, 1), vertex(b, h, current, 1, 1, 1),
                    vertex(b, h+.78, current, 1, 0, 1), vertex(a, h+.78, current, 0, 0, 1)}});
            }
            continue;
        }
        const bool water = current == Material::water;
        auto& vertices = water ? mesh.water : mesh.solid;
        const auto visible = [&](Material neighbor) { return neighbor != current && !occludes(neighbor); };
        std::array<bool, 6> exposed{};
        for (int side = 0; side < 4; ++side) exposed[side] = visible(adjoining[side][layer]);
        exposed[4] = visible(column[layer+1]);
        exposed[5] = !water && visible(column[layer-1]);
        if (std::ranges::none_of(exposed, [](bool face) { return face; })) continue;

        constexpr std::array shade{.78F, .78F, .78F, .78F, 1.0F, .56F};
        const float variation = .93F + .07F*static_cast<float>(mix(key ^ mix(static_cast<std::uint64_t>(y))) % 71)/70;
        const float alpha = water ? .77F : 1.0F;
        for (int face = 0; face < 6; ++face) {
            if (exposed[face]) surface(vertices, points, face, h, current, variation*shade[face], alpha);
        }
    }
    return mesh;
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
uniform vec2 optical_eye;
varying vec2 uv;
varying vec4 tint;
varying float optical_distance;
varying float fog_distance;

float inverse_sinh(float x) {
    if (x < 1.0) return log(x + sqrt(1.0 + x*x));
    float inverse = 1.0/x;
    return log(x) + log(1.0 + sqrt(1.0 + inverse*inverse));
}

void main() {
    vec3 position = observer * gl_Vertex.xyz;
    float height = gl_Vertex.w - eye;
    float eye_y = optical_eye.x;
    float eye_time = optical_eye.y;
    float delta = height*edge;
    float vertex_y = eye_y+delta;
    float vertex_time = length(vec2(1.0, vertex_y));
    float difference = eye_y*vertex_y > 0.0
        ? delta*(vertex_y+eye_y)/(eye_time*vertex_y+eye_y*vertex_time)
        : eye_time*vertex_y-eye_y*vertex_time;
    float radial = dot(position.yz, position.yz)/(position.x+1.0);
    float time = length(vec2(1.0, difference))/vertex_time+eye_time*radial;
    vec3 direction = vec3(position.y, difference/vertex_time-eye_y*radial, -position.z);
    vec3 view = direction/(edge*time);
    gl_Position = gl_ModelViewProjectionMatrix * vec4(view, 1.0);
    // The compact Klein coords lose depth precision near the sphere. Use the
    // Lorentz time coordinate to compute optical distance without that loss.
    float inverse_time = min(1.0, (1.0/vertex_time)/time);
    optical_distance = (log(1.0 + sqrt(1.0 - inverse_time*inverse_time)) - log(inverse_time))/edge;
    float horizontal = inverse_sinh(length(position.yz));
    float vertical = inverse_sinh(abs(difference));
    fog_distance = length(vec2(horizontal, 0.40*vertical))/edge;
    uv = gl_MultiTexCoord0.xy;
    tint = gl_Color;
}
)shader";
    constexpr const char* fragment_source = R"shader(#version 120
uniform sampler2D atlas;
uniform vec2 fog_range;
uniform vec3 fog_color;
uniform float inverse_depth_distance;
uniform bool outline;
varying vec2 uv;
varying vec4 tint;
varying float optical_distance;
varying float fog_distance;
void main() {
    gl_FragDepth = clamp(optical_distance*inverse_depth_distance, 0.0, 1.0);
    if (outline) {
        gl_FragDepth = max(0.0, gl_FragDepth - 0.00005);
        gl_FragColor = tint;
        return;
    }
    vec4 color = texture2D(atlas, uv) * tint;
    if (color.a < 0.16) discard;
    float fog = smoothstep(fog_range.x, fog_range.y, fog_distance);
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
    View view;
    std::vector<NearbyTile> offsets{neighborhood(Frame{}, initial_view_steps)};
    std::future<std::vector<NearbyTile>> extended_offsets;
    std::vector<Candidate> candidates;
    std::unordered_map<Block, Batch, BlockHash> meshes;
    MeshOrder mesh_age;
    std::size_t mesh_bytes{};
    std::uint64_t mesh_revision{};
    ViewBudget budget;
    double fog_distance{starting_fog};
    std::size_t drawn_columns{};
    int drawn_face_steps{};
    std::unordered_map<std::string, Text> labels;
    std::deque<std::string> label_order;
    int width{}, height{};

    explicit Data(SDL_Window* sdl, const std::filesystem::path& assets) : window(sdl) {
        try {
            atlas = load_atlas(assets);
            program = world_program();
            small = open_font(15);
            large = open_font(25);
            extended_offsets = std::async(std::launch::async, [] {
                return neighborhood(Frame{}, maximum_view_steps);
            });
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
        clear_meshes();
        if (atlas) glDeleteTextures(1, &atlas);
        if (program) glDeleteProgram(program);
    }

    void clear_meshes() {
        for (const auto& [key, mesh] : meshes) {
            if (mesh.buffer) glDeleteBuffers(1, &mesh.buffer);
        }
        meshes.clear();
        mesh_age.clear();
        mesh_bytes = 0;
    }

    using MeshIterator = decltype(meshes)::iterator;
    MeshIterator erase_mesh(MeshIterator it) {
        const auto& mesh = it->second;
        if (mesh.buffer) glDeleteBuffers(1, &mesh.buffer);
        mesh_bytes -= mesh.bytes;
        mesh_age.erase(mesh.age);
        return meshes.erase(it);
    }

    void invalidate(World& world) {
        if (mesh_revision == world.revision()) return;
        const auto& edited = world.last_edited_column();
        if (world.revision() != mesh_revision+1 || !edited) {
            clear_meshes();
        } else {
            for (auto it = meshes.begin(); it != meshes.end();) {
                const auto& batch = it->second;
                if (it->first.tile == *edited || std::ranges::find(batch.neighbors, *edited) != batch.neighbors.end()) {
                    it = erase_mesh(it);
                } else {
                    ++it;
                }
            }
        }
        mesh_revision = world.revision();
    }

    void upload(World& world, const Frame& frame, std::int64_t level) {
        std::array<Frame, 4> neighbors{};
        for (int side = 0; side < 4; ++side) neighbors[side] = frame.across(side);
        auto geometry = build_column(world, frame, neighbors, level);
        Batch mesh;
        mesh.frame = frame;
        for (int side = 0; side < 4; ++side) mesh.neighbors[side] = std::move(neighbors[side].center);
        mesh.solids = static_cast<GLsizei>(geometry.solid.size());
        mesh.water = static_cast<GLsizei>(geometry.water.size());
        if (mesh.solids || mesh.water) {
            geometry.solid.insert(geometry.solid.end(), geometry.water.begin(), geometry.water.end());
            const auto [min, max] = std::ranges::minmax_element(geometry.solid, {}, &Vert::height);
            mesh.min_height = min->height;
            mesh.max_height = max->height;
            mesh.bytes = geometry.solid.size()*sizeof(Vert);
        }
        while (meshes.size() >= mesh_cache_limit || mesh_bytes+mesh.bytes > mesh_byte_limit) {
            erase_mesh(meshes.find(mesh_age.front()));
        }
        if (mesh.bytes) {
            glGenBuffers(1, &mesh.buffer);
            glBindBuffer(GL_ARRAY_BUFFER, mesh.buffer);
            glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(mesh.bytes), geometry.solid.data(), GL_STATIC_DRAW);
        }
        const Block key{frame.center, level};
        mesh.age = mesh_age.insert(mesh_age.end(), key);
        mesh_bytes += mesh.bytes;
        meshes.emplace(key, std::move(mesh));
    }

    const Frame& address(std::size_t index) {
        auto& slot = view.addresses[index];
        if (!slot) {
            const auto& relative = offsets[index].frame;
            slot = Frame{view.anchor.transform(relative.center), view.anchor.transform(relative.x),
                view.anchor.transform(relative.z)};
            view.indices.emplace(slot->center, index);
        }
        return *slot;
    }

    void acquire(World& world, std::size_t index, std::int64_t level, int& built) {
        const auto& frame = address(index);
        const auto found = meshes.find({frame.center, level});
        if (found == meshes.end()) {
            upload(world, frame, level);
            ++built;
        } else {
            mesh_age.splice(mesh_age.end(), mesh_age, found->second.age);
        }
    }

    Matrix update_view(const Player& player) {
        if (extended_offsets.valid() && extended_offsets.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            // Breadth-first layouts share a prefix, so cached indices remain valid.
            offsets = extended_offsets.get();
            view.addresses.resize(offsets.size());
        }
        auto* current = find_tile(view, player.tile);
        const bool new_height = std::abs(player.feet.layer-view.level) > 10;
        if (!current || new_height) {
            if (view.tracking.empty() || new_height) {
                view.level = slab_of(player.feet.layer)*slab_height+slab_height/2;
            }
            view.anchor = player.tile;
            view.tracking = neighborhood(player.tile, 2);
            view.addresses.clear();
            view.addresses.resize(offsets.size());
            view.indices.clear();
            current = &view.tracking.front();
        }
        const auto tile_to_anchor = compose(current->local, orientation(player.tile, current->frame));
        return inverse(compose(tile_to_anchor, player.view));
    }

    void stream(Game& game, const Matrix& observer, double aspect) {
        invalidate(game.world);
        const ViewCone cone(game.player.pitch, aspect, game.player.optical_altitude(), 1.13);
        candidates.clear();
        const double pixel_limit = std::asinh(height*edge_length/(.70*std::tan(half_vertical_fov)))/edge_length;
        const bool extending = extended_offsets.valid();
        const double requested = extending ? 4.25 : std::clamp(pixel_limit, 4.5, maximum_fog);
        const double last_time = std::cosh((requested+.76)*edge_length);
        const auto add_band = [&](std::int64_t level) {
            const double eye = game.player.feet.relative_to(level)+eye_height;
            for (std::size_t i = 0; i < offsets.size(); ++i) {
                const auto point = transform_point(observer, center(offsets[i].local));
                if (point[0] > last_time || !cone.intersects(point, -view_height-eye, view_height+1-eye)) continue;
                candidates.push_back({i, level, point[0]});
            }
        };
        add_band(view.level);
        const auto surface = ground_layer+max_tree_height;
        if (view.level-view_height > surface) {
            const double ground_distance = (std::asinh(game.player.optical_altitude()*edge_length)
                + std::asinh(eye_height*edge_length))/edge_length;
            if (ground_distance < requested) {
                // Cover the terrain when the local band has moved above it.
                // Each layer belongs to at most one of these two bands.
                add_band(std::min(surface, view.level-2*view_height-1));
            }
        }
        std::ranges::sort(candidates, {}, &Candidate::time);

        const auto capacity = budget.columns();
        double boundary = last_time;
        if (candidates.size() > capacity) {
            boundary = candidates[capacity].time;
            candidates.resize(capacity);
        }
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(4);
        int built = 0;
        // Always keep the player's tile and its immediate neighbors available
        // during a turn or a change of anchor.
        for (std::size_t i = 0; offsets[i].steps <= 1; ++i) acquire(game.world, i, view.level, built);
        int resolved = 0;
        for (const auto& candidate : candidates) {
            const auto& slot = view.addresses[candidate.index];
            if (slot && meshes.contains({slot->center, candidate.level})) continue;
            if (built >= mesh_columns_per_frame || (resolved >= 7 && std::chrono::steady_clock::now() >= deadline)) {
                boundary = std::min(boundary, candidate.time);
                break;
            }
            acquire(game.world, candidate.index, candidate.level, built);
            ++resolved;
        }
        glBindBuffer(GL_ARRAY_BUFFER, 0);

        // Fade the neighboring tiles before the edge of either the prepared
        // view or the frame's draw budget becomes visible.
        const double covered = std::acosh(std::max(1.0, boundary))/edge_length-.64;
        const double limit = std::clamp(covered, 1.8, requested);
        fog_distance = std::min(limit, fog_distance+.13);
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
        const auto observer = update_view(game.player);
        const double aspect = static_cast<double>(width)/height;
        const double eye = game.player.feet.relative_to(view.level)+eye_height;
        stream(game, observer, aspect);
        const double optical_eye = game.player.optical_altitude()*edge_length;
        const ViewCone cone(game.player.pitch, aspect, game.player.optical_altitude());
        drawn_columns = 0;
        drawn_face_steps = 0;
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LEQUAL);
        glDisable(GL_BLEND);
        glMatrixMode(GL_PROJECTION);
        glLoadIdentity();
        const double optical_time = std::hypot(1.0, optical_eye);
        const double near = near_plane/optical_time;
        const double half = near*std::tan(half_vertical_fov);
        glFrustum(-half*aspect, half*aspect, -half, half, near, far_plane);
        glMatrixMode(GL_MODELVIEW);
        glLoadIdentity();
        glRotated(-game.player.pitch*180.0/std::numbers::pi, 1, 0, 0);

        glUseProgram(program);
        const auto observer_location = glGetUniformLocation(program, "observer");
        const auto outline_location = glGetUniformLocation(program, "outline");
        const auto eye_location = glGetUniformLocation(program, "eye");
        glUniform1i(outline_location, 0);
        glUniform1f(glGetUniformLocation(program, "inverse_depth_distance"), static_cast<float>(1/depth_distance));
        glUniform1f(eye_location, static_cast<float>(eye));
        glUniform1f(glGetUniformLocation(program, "edge"), static_cast<float>(edge_length));
        glUniform2f(glGetUniformLocation(program, "optical_eye"), static_cast<float>(optical_eye),
            static_cast<float>(optical_time));
        glUniform2f(glGetUniformLocation(program, "fog_range"), fog_distance*.70, fog_distance);
        glUniform3fv(glGetUniformLocation(program, "fog_color"), 1, sky.data());
        glUniform1i(glGetUniformLocation(program, "atlas"), 0);
        glBindTexture(GL_TEXTURE_2D, atlas);
        glEnableClientState(GL_VERTEX_ARRAY);
        glEnableClientState(GL_TEXTURE_COORD_ARRAY);
        glEnableClientState(GL_COLOR_ARRAY);

        const auto set_observer = [&](const Matrix& local) {
            std::array<float, 9> uniform{};
            for (int i = 0; i < 3; ++i) {
                for (int j = 0; j < 3; ++j) uniform[i+3*j] = static_cast<float>(local[i][j]);
            }
            glUniformMatrix3fv(observer_location, 1, GL_FALSE, uniform.data());
        };
        auto active_level = view.level;
        const auto set_level = [&](std::int64_t level) {
            if (level == active_level) return;
            active_level = level;
            glUniform1f(eye_location, static_cast<float>(game.player.feet.relative_to(level)+eye_height));
        };
        const auto draw_batch = [&](const Batch& batch, const Matrix& local, std::int64_t level, bool water) {
            set_level(level);
            set_observer(local);
            glBindBuffer(GL_ARRAY_BUFFER, batch.buffer);
            glVertexPointer(4, GL_FLOAT, sizeof(Vert), nullptr);
            glTexCoordPointer(2, GL_FLOAT, sizeof(Vert), reinterpret_cast<const void*>(offsetof(Vert, u)));
            glColorPointer(4, GL_FLOAT, sizeof(Vert), reinterpret_cast<const void*>(offsetof(Vert, red)));
            glDrawArrays(GL_TRIANGLES, water ? batch.solids : 0, water ? batch.water : batch.solids);
        };
        struct WaterBatch {
            const Batch* mesh;
            Matrix local;
            std::int64_t level;
        };
        std::vector<WaterBatch> water_batches;
        const double fog_time = std::cosh((fog_distance+.76)*edge_length);
        for (const auto& candidate : candidates) {
            if (candidate.time > fog_time) break;
            const auto& frame = view.addresses[candidate.index];
            if (!frame) continue;
            const auto found = meshes.find({frame->center, candidate.level});
            if (found == meshes.end()) continue;
            auto& batch = found->second;
            mesh_age.splice(mesh_age.end(), mesh_age, batch.age);
            if (!batch.buffer) continue;
            auto local = compose(observer, offsets[candidate.index].local);
            const double band_eye = game.player.feet.relative_to(candidate.level)+eye_height;
            if (!cone.intersects(center(local), batch.min_height-band_eye, batch.max_height-band_eye)) continue;
            if (batch.frame != *frame) local = compose(local, orientation(batch.frame, *frame));
            ++drawn_columns;
            drawn_face_steps = std::max(drawn_face_steps, offsets[candidate.index].steps);
            if (batch.solids) draw_batch(batch, local, candidate.level, false);
            if (batch.water) water_batches.push_back({&batch, local, candidate.level});
        }
        if (!water_batches.empty()) {
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            glDepthMask(GL_FALSE);
            for (auto i = water_batches.rbegin(); i != water_batches.rend(); ++i) {
                draw_batch(*i->mesh, i->local, i->level, true);
            }
            glDepthMask(GL_TRUE);
            glDisable(GL_BLEND);
        }
        glDisableClientState(GL_VERTEX_ARRAY);
        glDisableClientState(GL_TEXTURE_COORD_ARRAY);
        glDisableClientState(GL_COLOR_ARRAY);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glDisable(GL_TEXTURE_2D);

        if (hit && !game.inventory_open) {
            if (const auto selected = view.indices.find(hit->tile.center); selected != view.indices.end()) {
                const bool water = hit->material == Material::water;
                const double lower = static_cast<double>(hit->layer-view.level);
                const double upper = lower+(water ? .84 : 1);
                set_level(view.level);
                set_observer(compose(observer, offsets[selected->second].local));
                glUniform1i(outline_location, 1);
                constexpr std::array endpoints{std::array{0.0, 0.0}, std::array{1.0, 0.0},
                    std::array{1.0, 1.0}, std::array{0.0, 1.0}};
                const auto point = [&](double u, double v, double y) {
                    const auto p = square_point(u, v);
                    glVertex4d(p[0], p[1], p[2], y);
                };
                glColor3f(.23F, .28F, .19F);
                glLineWidth(1.5F);
                glBegin(GL_LINES);
                for (int i = 0; i < 4; ++i) {
                    const auto [u, v] = endpoints[i];
                    const auto [x, z] = endpoints[(i+1)%4];
                    for (int j = 0; j < wall_height_segments; ++j) {
                        point(u, v, std::lerp(lower, upper, static_cast<double>(j)/wall_height_segments));
                        point(u, v, std::lerp(lower, upper, static_cast<double>(j+1)/wall_height_segments));
                    }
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
            }
        }
        glUseProgram(0);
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
                    + "    FPS " + std::to_string(static_cast<unsigned>(input.fps))
                    + "    View " + std::to_string(static_cast<int>(fog_distance*10)/10.0).substr(0, 3);
                fill({19, input.show_help ? 101 : 19, 336, 28}, .10F, .17F, .15F, .84F);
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

void Renderer::observe_frame(double seconds) {
    data_->budget.observe(seconds);
}

RenderStats Renderer::stats() const {
    return {data_->fog_distance, data_->drawn_columns, data_->drawn_face_steps};
}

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

float Renderer::depth_at(double x, double y) const {
    // The smoke scene supplies normalized device coordinates.
    const int column = static_cast<int>((x+1)*.5*data_->width);
    const int row = static_cast<int>((y+1)*.5*data_->height);
    float depth = 1;
    glReadPixels(column, row, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &depth);
    return depth;
}

}  // namespace hc
