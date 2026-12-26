/*********************************************************
 * Copyright (C) 2021, Val Doroshchuk <valbok@gmail.com> *
 *                                                       *
 * This file is part of QtAVPlayer.                      *
 * Free Qt Media Player based on FFmpeg.                 *
 *********************************************************/

#ifndef QAVFILTERS_P_H
#define QAVFILTERS_P_H

//
//  W A R N I N G
//  -------------
//
// This file is not part of the Qt API. It exists purely as an
// implementation detail. This header file may change from version to
// version without notice, or even be removed.
//
// We mean it.
//

#include <QtAVPlayer/qtavplayerglobal.h>
#include "qavframe.h"
#include "qavfilter_p.h"
#include "qavfiltergraph_p.h"
#include <QMutex>
#include <map>
#include <vector>
#include <memory>

QT_BEGIN_NAMESPACE

class Q_AVPLAYER_EXPORT QAVFilters
{
public:
    QAVFilters() = default;
    int createFilters(
        const QList<QString> &filterDescs,
        const QAVFrame &frame,
        const QAVStream &videoStream,
        const QAVStream &audioStream);
    int write(
        AVMediaType mediaType,
        const QAVFrame &decodedFrame);
    int read(
        AVMediaType mediaType,
        const QAVFrame &decodedFrame,
        QList<QAVFrame> &filteredFrames);
    QList<QString> filterDescs() const;
    bool isEmpty() const;
    void flush();
    void clear();

private:
    Q_DISABLE_COPY(QAVFilters)

    // A filter graph which handles one media type is not shared by the streams of this media type:
    // filters of the streams other than the one the filters are created with
    struct StreamFilter
    {
        std::unique_ptr<QAVFilterGraph> graph;
        std::unique_ptr<QAVFilter> filter;
    };
    struct StreamFilters
    {
        // The filters are created with this stream
        QAVStream stream;
        // Per filter, whether it is not shared by the streams
        std::vector<bool> separate;
        // Per stream, then per filter
        std::map<int, std::vector<StreamFilter>> filters;
        // Frames read from the filters which are replaced, not yet given
        QList<QAVFrame> frames;
    };

    int createStreamFilters(const QAVFrame &frame, StreamFilters &streamFilters);
    int replaceFilter(size_t graphIndex, size_t filterIndex, const QAVFrame &frame);
    static bool supports(const QAVFilterGraph &graph, const QAVFrame &frame);
    static bool supports(const std::vector<StreamFilter> &filters, const QAVFrame &frame);
    int writeFrame(
        const QAVFrame &decodedFrame,
        const std::vector<std::unique_ptr<QAVFilter>> &filters,
        StreamFilters &streamFilters);
    static int readFrames(
        const QAVFrame &decodedFrame,
        const std::vector<std::unique_ptr<QAVFilter>> &filters,
        StreamFilters &streamFilters,
        QList<QAVFrame> &filteredFrames);
    static bool filtersEmpty(
        const std::vector<std::unique_ptr<QAVFilter>> &filters,
        const StreamFilters &streamFilters);
    static void flushFilters(
        const std::vector<std::unique_ptr<QAVFilter>> &filters,
        const StreamFilters &streamFilters);

    QList<QString> m_filterDescs;
    std::vector<std::unique_ptr<QAVFilterGraph>> m_filterGraphs;
    std::vector<std::unique_ptr<QAVFilter>> m_videoFilters;
    std::vector<std::unique_ptr<QAVFilter>> m_audioFilters;
    StreamFilters m_videoStreamFilters;
    StreamFilters m_audioStreamFilters;
    mutable QMutex m_mutex;
};

QT_END_NAMESPACE

#endif
