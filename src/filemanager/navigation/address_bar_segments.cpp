#include "filemanager/navigation/address_bar_segments.h"

#include "render/backend/render_backend.h"
#include "render/core/shader_program.h"
#include "ui/palette.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace filemanager {
  namespace {
    constexpr char kVertexShader[] = R"(
precision highp float;
attribute vec2 a_position;
uniform vec2 u_surface_size;
uniform vec4 u_shape;
uniform mat3 u_transform;
varying vec2 v_position;
void main() {
    v_position = a_position * u_shape.xy;
    vec2 point = (u_transform * vec3(v_position, 1.0)).xy / u_surface_size;
    gl_Position = vec4(point.x * 2.0 - 1.0, 1.0 - point.y * 2.0, 0.0, 1.0);
}
)";

    constexpr char kFragmentShader[] = R"(
precision highp float;
uniform vec4 u_shape;
uniform vec4 u_color;
uniform float u_aa;
varying vec2 v_position;
void main() {
    float taper = abs(2.0 * v_position.y / u_shape.y - 1.0);
    float left = u_shape.w * u_shape.z * (1.0 - taper);
    float right = u_shape.x - u_shape.z * taper;
    float coverage = smoothstep(0.0, u_aa, min(v_position.x - left, right - v_position.x));
    float alpha = u_color.a * coverage;
    gl_FragColor = vec4(u_color.rgb * alpha, alpha);
}
)";

    class SegmentProgram final : public RenderExtension {
    public:
      void destroy() override { m_program.destroy(); }
      void abandon() noexcept override { m_program.abandon(); }

      void draw(const CustomDrawContext& context, const AddressBarSegment& segment, Color color) {
        if (!m_program.isValid()) {
          m_program.create(kVertexShader, kFragmentShader);
          m_position = static_cast<GLuint>(glGetAttribLocation(m_program.id(), "a_position"));
          m_surface = glGetUniformLocation(m_program.id(), "u_surface_size");
          m_shape = glGetUniformLocation(m_program.id(), "u_shape");
          m_transform = glGetUniformLocation(m_program.id(), "u_transform");
          m_color = glGetUniformLocation(m_program.id(), "u_color");
          m_aa = glGetUniformLocation(m_program.id(), "u_aa");
        }
        constexpr std::array<GLfloat, 8> vertices{0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 1.0F, 1.0F, 1.0F};
        const Mat3 transform = context.transform * Mat3::translation(segment.x, segment.y);
        glUseProgram(m_program.id());
        glUniform2f(m_surface, context.surfaceWidth, context.surfaceHeight);
        glUniform4f(
            m_shape,
            segment.width,
            segment.height,
            segment.depth,
            segment.notched ? 1.0F : 0.0F
        );
        glUniformMatrix3fv(m_transform, 1, GL_FALSE, transform.m.data());
        glUniform4f(m_color, color.r, color.g, color.b, color.a * context.opacity);
        glUniform1f(m_aa, 1.0F / std::max(context.pixelScaleX, 0.01F));
        glVertexAttribPointer(m_position, 2, GL_FLOAT, GL_FALSE, 0, vertices.data());
        glEnableVertexAttribArray(m_position);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        glDisableVertexAttribArray(m_position);
      }

    private:
      ShaderProgram m_program;
      GLuint m_position = 0;
      GLint m_surface = -1;
      GLint m_shape = -1;
      GLint m_transform = -1;
      GLint m_color = -1;
      GLint m_aa = -1;
    };
  } // namespace

  bool AddressBarSegment::contains(float pointX, float pointY) const {
    const float relativeY = pointY - y;
    if (relativeY < 0.0F || relativeY >= height)
      return false;
    const float taper = std::abs(2.0F * relativeY / height - 1.0F);
    const float left = x + (notched ? depth * (1.0F - taper) : 0.0F);
    const float right = x + width - depth * taper;
    return pointX >= left && pointX < right;
  }

  AddressBarSegments::AddressBarSegments() {
    setParticipatesInLayout(false);
    setHitTestVisible(false);
    setZIndex(-1);
  }

  void AddressBarSegments::setSegments(std::vector<AddressBarSegment> segments) {
    if (m_segments != segments) {
      m_segments = std::move(segments);
      markPaintDirty();
    }
  }

  void AddressBarSegments::draw(RenderBackend& backend, const CustomDrawContext& context) const {
    if (m_segments.empty())
      return;
    auto& program = backend.extension<SegmentProgram>();
    const auto muted = colorForRole(ColorRole::SurfaceContainerHigh);
    const auto current = lerpColor(muted, colorForRole(ColorRole::Primary), 0.18F);
    for (const auto& segment : m_segments)
      program.draw(context, segment, segment.current ? current : muted);
  }
} // namespace filemanager
