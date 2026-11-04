/*
 * Copyright (C) 2013-2015 Canonical Ltd.
 *
 * This program is free software: you can redistribute it and/or modify it under
 * the terms of the GNU Lesser General Public License version 3, as published by
 * the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranties of MERCHANTABILITY,
 * SATISFACTORY QUALITY, or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#ifndef MIRBUFFERSGTEXTURE_H
#define MIRBUFFERSGTEXTURE_H


#include <mir/version.h>

#if MIR_SERVER_VERSION >= MIR_VERSION_NUMBER(2, 20, 0)
namespace mir::graphics
{
class Buffer;
class GLRenderingProvider;
namespace gl
{
class Texture;
}
}
#endif

#include <QSGTexture>

#include <QtGui/qopengl.h>

#if MIR_SERVER_VERSION < MIR_VERSION_NUMBER(2, 20, 0)
#include <miroil/mirbuffer.h>

class MirGlBuffer;
#endif

class MirBufferSGTexture : public QSGTexture
{
    Q_OBJECT
public:
    MirBufferSGTexture();
    virtual ~MirBufferSGTexture();

    // virtual so tests can substitute a texture that needs no GL context
#if MIR_SERVER_VERSION < MIR_VERSION_NUMBER(2, 20, 0)
    virtual void setBuffer(const std::shared_ptr<mir::graphics::Buffer>& buffer);
#else
    virtual void setBuffer(const std::shared_ptr<mir::graphics::Buffer>& buffer, mir::graphics::GLRenderingProvider& glProvider);
    virtual std::shared_ptr<mir::graphics::Buffer> buffer() const;
#endif
    virtual void freeBuffer();
    virtual bool hasBuffer() const;

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    qint64 comparisonKey() const override;
    QRhiTexture *rhiTexture() const override;
    void commitTextureOperations(QRhi *rhi, QRhiResourceUpdateBatch *resourceUpdates) override;
#else
    int textureId() const override;
    void bind() override;
#endif
    QSize textureSize() const override;
    bool hasAlphaChannel() const override;
    bool hasMipmaps() const override { return false; }
    void setTextureSize(const QSize& size);

private:
#if MIR_SERVER_VERSION < MIR_VERSION_NUMBER(2, 20, 0)
    std::shared_ptr<MirGlBuffer> m_mirBuffer;
#else
    std::shared_ptr<mir::graphics::Buffer> m_mirBuffer;
    std::shared_ptr<mir::graphics::gl::Texture> m_mirTexture;
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    std::unique_ptr<QRhiTexture> m_rhiTexture;
#endif
#endif
    QSize m_textureSize;
};

#endif // MIRBUFFERSGTEXTURE_H
