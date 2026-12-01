/*----------------------------------------------------------------------*\
| This file is part of WoW Model Viewer                                  |
|                                                                        |
| WoW Model Viewer is free software: you can redistribute it and/or      |
| modify it under the terms of the GNU General Public License as         |
| published by the Free Software Foundation, either version 3 of the     |
| License, or (at your option) any later version.                        |
|                                                                        |
| WoW Model Viewer is distributed in the hope that it will be useful,    |
| but WITHOUT ANY WARRANTY; without even the implied warranty of         |
| MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the          |
| GNU General Public License for more details.                           |
|                                                                        |
| You should have received a copy of the GNU General Public License      |
| along with WoW Model Viewer.                                           |
| If not, see <http://www.gnu.org/licenses/>.                            |
\*----------------------------------------------------------------------*/

/*
 * WowheadImporter.cpp
 *
 *  Created on: 1 dec. 2013
 *   Copyright: 2013 , WoW Model Viewer (http://wowmodelviewer.net)
 */

#define _WOWHEADIMPORTER_CPP_
#include "WowheadImporter.h"
#undef _WOWHEADIMPORTER_CPP_

// Includes / class Declarations
//--------------------------------------------------------------------
// STL

// Qt
#include <QEventLoop>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUrl>

// Irrlicht

// Externals

// Other libraries
#include "database.h" // ItemRecord
#include "NPCInfos.h"

// Current library


// Namespaces used
//--------------------------------------------------------------------

// Beginning of implementation
//--------------------------------------------------------------------


// Constructors
//--------------------------------------------------------------------


// Destructor
//--------------------------------------------------------------------


// The fetch waits inside an event loop on the interface's thread: a server that goes silent
// must not hold the window for good, and a page is never anywhere near this size.
static const int WOWHEAD_TIMEOUT_MS = 15000;
static const qint64 WOWHEAD_MAX_BYTES = 5 * 1024 * 1024;

// The address the import will fetch: https, and a wowhead.com host. Users paste links with
// http:// or with no scheme at all, so both are turned into https first. Any other host
// gives an empty QUrl -- "wowhead" somewhere in the text used to be enough, which made the
// importer fetch whatever address a pasted link named.
static QUrl wowheadUrl(const QString & inputUrl)
{
  QString s = inputUrl.trimmed();
  if (s.startsWith("http://", Qt::CaseInsensitive))
    s.replace(0, 7, "https://");
  else if (!s.startsWith("https://", Qt::CaseInsensitive))
    s.prepend("https://");

  const QUrl url(s);
  const QString host = url.host().toLower();
  if (!url.isValid() || !(host == "wowhead.com" || host.endsWith(".wowhead.com")))
    return QUrl();

  return url;
}

// Public methods
//--------------------------------------------------------------------
bool WowheadImporter::acceptURL(QString url) const
{
  return wowheadUrl(url).isValid();
}

NPCInfos * WowheadImporter::importNPC(QString urlToGrab) const
{
  NPCInfos * result = NULL;

  // Get the HTML...
  QString htmldata = QString(getURLData(urlToGrab)).toUtf8();
  if (htmldata.isNull() || htmldata.isEmpty())
    return NULL;

  // let's go : finding name
  // extract global infos
  QString infos = extractSubString(htmldata, "(g_npcs[", ";");

  // finding name
  QString NPCName = extractSubString(infos, "name\":\"", "\",");

  // finding type
  int NPCType = extractSubString(infos, "type\":", "}").toInt();

  // finding id
  int NPCId = extractSubString(infos, "id\":", ",").toInt();

  // display id
  QString NPCDispIdstr = extractSubString(htmldata, "ModelViewer.show({");
  NPCDispIdstr = extractSubString(NPCDispIdstr, "displayId&quot;:", "}");

  if (NPCDispIdstr.indexOf(",") != -1) // comma at end of id
    NPCDispIdstr = NPCDispIdstr.mid(0, NPCDispIdstr.indexOf(","));

  int NPCDispId = NPCDispIdstr.toInt();

  // page fetched but no usable model id parsed -> treat as a failure so the user gets a
  // clear error rather than a silently broken import
  if (NPCDispId <= 0)
    return NULL;

  result = new NPCInfos();

  result->name = NPCName.toStdWString();
  result->type = NPCType;
  result->id = NPCId;
  result->displayId = NPCDispId;

  return result;
}

ItemRecord * WowheadImporter::importItem(QString urlToGrab) const
{
  ItemRecord * result = NULL;

  // Get the HTML...
  QString htmldata = QString(getURLData(urlToGrab)).toUtf8();
  if (htmldata.isNull() || htmldata.isEmpty())
    return NULL;

  // let's go : finding name
  // extract global infos
  QString data = extractSubString(htmldata, "(g_items[", ";");
  data = extractSubString(data, "],");
  data.chop(1);
  
  QJsonParseError error;
  QJsonObject infos = QJsonDocument::fromJson(data.toUtf8(), &error).object();

  LOG_INFO << error.errorString();

  if (infos.count() != 0)
  {
    result = new ItemRecord();

    result->name = infos.value("name").toString().toUtf8();
    result->type = infos.value("slot").toInt();
    result->id = infos.value("id").toInt();
    result->model = infos.value("displayid").toInt();  
    result->itemclass = infos.value("classs").toInt();
    result->subclass = infos.value("subclass").toInt();
  }

  return result;
}


// Protected methods
//--------------------------------------------------------------------

// Private methods
//--------------------------------------------------------------------
QString WowheadImporter::extractSubString(QString & datas, QString beginPattern, QString endPattern) const
{
  QString result;
  try
  {
    result = datas.mid(datas.indexOf(beginPattern, 0, Qt::CaseInsensitive)+beginPattern.length());
    if (!endPattern.isEmpty())
      result = result.mid(0, result.indexOf(endPattern, 0, Qt::CaseInsensitive));
  }
  catch (...)
  {
  }
  return result;
}

QByteArray WowheadImporter::getURLData(QString inputUrl) const
{
  // Wowhead is HTTPS-only, and users routinely paste a bare "www.wowhead.com/npc=..."
  // with no scheme -- QUrl/QNetworkAccessManager cannot fetch a schemeless URL, which is
  // exactly the "URL cannot be reached" failure. Normalise to https:// and follow any
  // redirects (http->https, www/non-www, trailing slash).
  const QUrl url = wowheadUrl(inputUrl);
  if (!url.isValid())
    return QByteArray();

  QNetworkAccessManager manager;
  QNetworkRequest request(url);
  request.setRawHeader("User-Agent", "WoWModelViewer");
  request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
  QNetworkReply *response = manager.get(request);
  QEventLoop eventLoop;
  connect(response, SIGNAL(finished()), &eventLoop, SLOT(quit()));
  connect(response, SIGNAL(error(QNetworkReply::NetworkError)), &eventLoop, SLOT(quit()));

  bool oversized = false;
  connect(response, &QNetworkReply::downloadProgress, &eventLoop,
          [&oversized, response](qint64 received, qint64) {
            if (received > WOWHEAD_MAX_BYTES && !oversized)
            {
              oversized = true;
              response->abort(); // ends the reply, and with it the loop
            }
          });
  // The progress signal above comes only a few times a second, and the reply keeps all that
  // arrives in between: a fast sender got well over a hundred megabytes in before the limit
  // was looked at. This one comes with the data itself. (A read buffer size is no help: the
  // reply then stops reading at the limit and the request sits there until it times out.)
  connect(response, &QIODevice::readyRead, &eventLoop,
          [&oversized, response]() {
            if (response->bytesAvailable() > WOWHEAD_MAX_BYTES && !oversized)
            {
              oversized = true;
              response->abort();
            }
          });
  QTimer timeout;
  timeout.setSingleShot(true);
  connect(&timeout, SIGNAL(timeout()), &eventLoop, SLOT(quit()));
  timeout.start(WOWHEAD_TIMEOUT_MS);
  eventLoop.exec();

  if (oversized || !response->isFinished())
  {
    LOG_ERROR << "Wowhead:" << (oversized ? "the page is larger than any real one, dropped." : "no answer within the time limit.");
    response->abort();
    response->deleteLater();
    return QByteArray();
  }

  QByteArray htmldata = response->readAll(); // Source should be stored here
  response->deleteLater();

  return htmldata;
}