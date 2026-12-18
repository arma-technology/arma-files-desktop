/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef DXF_PARSER_H
#define DXF_PARSER_H

#include "cadmodel.h"

#include <functional>

/**
 * DXF reader building the drawing model. Model space objects are not kept
 * but handed to @p onModel — a large drawing has hundreds of thousands.
 *
 * Ported from ARMA Files (viewer/cad/DxfParser.kt).
 */
namespace DxfParser
{
/** @return False if @p data is not a DXF file. */
bool parse(const QByteArray &data, CadDrawing *drawing, const std::function<void(CadEntityPtr)> &onModel);
}

#endif
